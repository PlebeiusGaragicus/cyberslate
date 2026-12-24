#!/usr/bin/env python3
"""btd-test.py — host tests for cyberslate-btd (BlueKitchen BTstack daemon).

Drives cyberslate-btd-host against a mock H4 HCI controller UNIX socket so we verify:
  - HCI bring-up to WORKING (Reset, Read BD_ADDR, Buffer Size, Features, SSP, Name/CoD)
  - Control socket CLI & subscribe events (ping, status, dump, on, off, pin, swap, route)
  - State persistence across restarts (pinned slots #1/#2, default route)
  - Radio mode enforcement (No emissions blocks BT and powers off live; Boondocking allows BT)
  - Who may link and pair (a stranger's link refused, no new key unasked, the address a `pair` named may pair)
  - Direct PCM socket framing (PCM_CMD_ROUTE, PCM_CMD_PCM, FLUSH, PAUSE, DRAIN, CLICK)
  - Across a sleep, by the real power daemon's word and with no shell: off at the suspend's countdown, on at the wake
  - Clean shutdown & socket cleanup
"""
import json
import os
import select
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if len(sys.argv) > 1:
    CYBERSLATE_HOST = os.path.abspath(sys.argv[1])
    BDIR = os.path.dirname(CYBERSLATE_HOST)
else:
    BDIR = os.environ.get("BUILD_DIR") or os.path.join(os.path.dirname(ROOT), ".build", "cyberslate")
    CYBERSLATE_HOST = os.path.join(BDIR, "cyberslate-host")
BTD = os.path.join(BDIR, "cyberslate-btd-host")


class MockHciController:
    """Minimal H4 HCI controller over a UNIX stream socket (mirrors MT6631 capabilities)."""

    def __init__(self, path):
        self.path = path
        self.stop_ev = threading.Event()
        self.opcodes = []
        self.cmds = []      # (opcode, params) of every command, in order
        self.conn = None    # the daemon's connection (inject)
        self.srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        if os.path.exists(path):
            os.unlink(path)
        self.srv.bind(path)
        self.srv.listen(4)
        self.srv.setblocking(False)
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def close(self):
        self.stop_ev.set()
        self.thread.join(timeout=2)
        try:
            self.srv.close()
        except OSError:
            pass
        if os.path.exists(self.path):
            os.unlink(self.path)

    def _reply_cc(self, conn, opcode, payload=b""):
        # H4 Event (0x04), Command Complete (0x0E), len, num_hci=1, opcode LE, status=0, payload
        body = struct.pack("<BHB", 1, opcode, 0) + payload
        pkt = struct.pack("<BBB", 0x04, 0x0E, len(body)) + body
        conn.sendall(pkt)

    def inject(self, event, payload):
        """An HCI event from the controller (H4), as a remote device would cause."""
        self.conn.sendall(struct.pack("<BBB", 0x04, event, len(payload)) + payload)

    def sent(self, opcode, start=0):
        """The parameters of the commands with this opcode since `start` (an index into cmds)."""
        return [p for o, p in self.cmds[start:] if o == opcode]

    def _handle_cmd(self, conn, opcode, params):
        self.opcodes.append(opcode)
        self.cmds.append((opcode, params))
        if opcode == 0x1001:  # Read Local Version Info
            # hci_ver=8 (4.2), rev=0, lmp_ver=8, mfg=0x0046 (MediaTek), lmp_sub=0
            self._reply_cc(conn, opcode, struct.pack("<BHBHH", 8, 0, 8, 0x0046, 0))
        elif opcode == 0x1002:  # Read Local Supported Commands (64 bytes, all basic bits set)
            self._reply_cc(conn, opcode, bytes([0xFF] * 64))
        elif opcode == 0x1003:  # Read Local Supported Features (8 bytes: EDR + SSP + eSCO + LE)
            self._reply_cc(conn, opcode, bytes([0xFF, 0xFF, 0x8F, 0xFE, 0xDB, 0xFF, 0x7B, 0x87]))
        elif opcode == 0x1004:  # Read Local Extended Features
            page = params[0] if params else 0
            if page == 0:
                feats = bytes([0xFF, 0xFF, 0x8F, 0xFE, 0xDB, 0xFF, 0x7B, 0x87])
            else:
                feats = bytes([0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00])
            self._reply_cc(conn, opcode, struct.pack("<BB", page, 1) + feats)
        elif opcode == 0x1005:  # Read Buffer Size (MT6631: ACL 6x1021, SCO 1x184)
            self._reply_cc(conn, opcode, struct.pack("<HBHH", 1021, 184, 6, 1))
        elif opcode == 0x1009:  # Read BD_ADDR (11:22:33:44:55:66 -> LE bytes)
            self._reply_cc(conn, opcode, bytes([0x66, 0x55, 0x44, 0x33, 0x22, 0x11]))
        elif opcode == 0x2002:  # LE Read Buffer Size
            self._reply_cc(conn, opcode, struct.pack("<HB", 251, 8))
        elif opcode == 0x2003:  # LE Read Local Supported Features
            self._reply_cc(conn, opcode, bytes([0x1F, 0, 0, 0, 0, 0, 0, 0]))
        elif opcode == 0x200F:  # LE Read White List Size
            self._reply_cc(conn, opcode, bytes([8]))
        elif opcode == 0x201C:  # LE Read Supported States
            self._reply_cc(conn, opcode, bytes([0xFF] * 8))
        elif opcode == 0x202F:  # LE Read Maximum Data Length
            self._reply_cc(conn, opcode, struct.pack("<HHHH", 251, 2120, 251, 2120))
        elif opcode == 0x0C58:  # Read Inquiry Response TX Power Level
            self._reply_cc(conn, opcode, struct.pack("<b", 0))
        elif opcode == 0x0401:  # Inquiry -> Command Status + Inquiry Complete
            body = struct.pack("<BBH", 0, 1, opcode)
            conn.sendall(struct.pack("<BBB", 0x04, 0x0F, len(body)) + body)
        elif opcode == 0x200C:  # LE Set Scan Enable
            self._reply_cc(conn, opcode)
            if params and params[0] == 1:
                # Inject an HCI_EVENT_LE_META (0x3E) Advertising Report (subevent 0x02) carrying Bitchat's UUID128
                svc_be = bytes.fromhex("F47B5E2D4A9E4C5A9B3F8E1D2C3A4B5C")
                ad = bytes([17, 0x07]) + svc_be[::-1]
                # subevent=0x02, num_reports=1, ev_type=0, addr_type=1 (random), addr LE (AA:BB:CC:DD:EE:FF), dlen, data, rssi=-55
                peer_le = bytes([0xFF, 0xEE, 0xDD, 0xCC, 0xBB, 0xAA])
                meta = bytes([0x02, 1, 0, 1]) + peer_le + bytes([len(ad)]) + ad + struct.pack("<b", -55)
                conn.sendall(struct.pack("<BBB", 0x04, 0x3E, len(meta)) + meta)
        else:
            self._reply_cc(conn, opcode)

    def _run(self):
        while not self.stop_ev.is_set():
            r, _, _ = select.select([self.srv], [], [], 0.05)
            if not r:
                continue
            try:
                conn, _ = self.srv.accept()
            except OSError:
                continue
            conn.settimeout(0.1)
            self.conn = conn
            buf = bytearray()
            while not self.stop_ev.is_set():
                try:
                    chunk = conn.recv(4096)
                    if not chunk:
                        break
                    buf.extend(chunk)
                except socket.timeout:
                    continue
                except OSError:
                    break
                while buf:
                    ptype = buf[0]
                    if ptype == 0x01:
                        if len(buf) < 4:
                            break
                        opcode = buf[1] | (buf[2] << 8)
                        plen = buf[3]
                        if len(buf) < 4 + plen:
                            break
                        params = bytes(buf[4 : 4 + plen])
                        del buf[: 4 + plen]
                        try:
                            self._handle_cmd(conn, opcode, params)
                        except OSError:
                            buf.clear()
                            break
                    else:
                        del buf[:1]
            try:
                conn.close()
            except OSError:
                pass


def btd_cmd(sock_path, *args):
    p = subprocess.run([BTD, "--sock", sock_path, "--cmd", *args],
                       capture_output=True, text=True, timeout=5)
    assert p.returncode == 0, f"cmd {args} failed ({p.returncode}): {p.stderr}"
    return p.stdout.strip()


def wait_for(fn, timeout=8.0, step=0.05):   # (long: the whole suite runs beside it)
    end = time.time() + timeout
    last = None
    while time.time() < end:
        try:
            v = fn()
            if v:
                return v
        except Exception as e:
            last = e
        time.sleep(step)
    raise AssertionError(f"timeout waiting for condition (last={last})")


def start_btd(tmp, hci_path, extra=()):
    sock = os.path.join(tmp, "btd.sock")
    pcm = os.path.join(tmp, "a2dp.pcm")
    db = os.path.join(tmp, "btstack.tlv")
    state = os.path.join(tmp, "bt-devices.conf")
    rconf = os.path.join(tmp, "radio.conf")
    logf = os.path.join(tmp, "btd.log")
    cmd = [
        BTD, "--sock", sock, "--pcm", pcm, "--db", db, "--state", state,
        "--dev", hci_path, "--unix-hci", "--radio-conf", rconf, "--log", logf,
        *extra,
    ]
    # the run's own folder, for the daemon and every shell this test starts: what another session's shell has in
    # front on this Mac (the idle check reads "front") is not this test's
    os.environ["CYBERSLATE_RUN_DIR"] = os.path.join(tmp, "run")
    os.makedirs(os.environ["CYBERSLATE_RUN_DIR"], exist_ok=True)
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    wait_for(lambda: os.path.exists(sock))
    return proc, sock, pcm, state, rconf, logf


def stop_btd(proc):
    if proc.poll() is None:
        proc.send_signal(signal.SIGTERM)
        try:
            proc.wait(timeout=4)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


def main():
    if not os.path.exists(BTD):
        print(f"missing {BTD}; run build.sh --host first", file=sys.stderr)
        sys.exit(1)

    passed = 0

    def ok(name):
        nonlocal passed
        passed += 1
        print(f"ok   {name}")

    with tempfile.TemporaryDirectory(prefix="btd-test-") as tmp:
        hci_path = os.path.join(tmp, "hci.sock")
        hci = MockHciController(hci_path)
        proc = None
        try:
            # 1. Start daemon -> reaches HCI WORKING via mock H4 controller
            proc, sock, pcm, state, rconf, logf = start_btd(tmp, hci_path)
            assert btd_cmd(sock, "ping") == "ok pong"
            ok("ping")

            st = wait_for(lambda: (lambda s: s if "state=ON" in s else None)(btd_cmd(sock, "status")))
            assert "radio=1" in st and "route=both" in st and "nconn=0" in st, st
            assert 0x0C03 in hci.opcodes and 0x1009 in hci.opcodes, hci.opcodes
            ok("hci bring-up to WORKING")

            # 2. Dump format
            dmp = btd_cmd(sock, "dump")
            assert "R 1" in dmp and "S 1" in dmp and "D both" in dmp and "L 1 -" in dmp and "L 2 -" in dmp, dmp
            assert dmp.endswith("END"), dmp
            ok("dump snapshot")

            # 3. Subscribe event stream + route/pin/swap
            sub = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            sub.connect(sock)
            sub.settimeout(2.0)
            sub.sendall(b"subscribe\n")
            init_ev = sub.recv(4096).decode()
            assert "ok subscribed" in init_ev and "event state ON" in init_ev, init_ev

            assert btd_cmd(sock, "pin", "1", "B8:84:11:08:47:8A") == "ok pinned"
            assert btd_cmd(sock, "pin", "2", "C0:86:B3:BA:B8:1D") == "ok pinned"
            assert btd_cmd(sock, "route", "1") == "ok route"
            ev_data = sub.recv(4096).decode()
            assert "event route 1" in ev_data, ev_data
            assert btd_cmd(sock, "swap") == "ok swapped"
            sub.close()

            dmp2 = btd_cmd(sock, "dump")
            assert "L 1 - 0 0 0 -1 -1 0 C0:86:B3:BA:B8:1D -" in dmp2, dmp2
            assert "L 2 - 0 0 0 -1 -1 0 B8:84:11:08:47:8A -" in dmp2, dmp2
            assert "D 1" in dmp2, dmp2
            ok("pin, swap, route + subscribe events")

            # 4. PCM socket framing (PCM_CMD_ROUTE + PCM + FLUSH + CLICK + DRAIN 1-byte ACK)
            ps = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            ps.settimeout(2.0)
            ps.connect(pcm)
            # PCM_CMD_ROUTE (cmd=6, len=4, mask=2)
            ps.sendall(struct.pack("<III", 6, 4, 2))
            # PCM_CMD_PCM (cmd=1, 128 stereo frames = 512 bytes)
            ps.sendall(struct.pack("<II", 1, 512) + b"\x00" * 512)
            # PCM_CMD_CLICK (cmd=5, 5280 stereo frames = 21120 bytes: play/pause click size, must NOT drop socket)
            ps.sendall(struct.pack("<II", 5, 21120) + b"\x00" * 21120)
            ps.sendall(struct.pack("<II", 3, 0))   # PAUSE
            ps.sendall(struct.pack("<II", 2, 0))   # FLUSH
            ps.sendall(struct.pack("<II", 4, 0))   # DRAIN -> expects 0x01 ACK!
            ack = ps.recv(1)
            assert ack == b"\x01", f"expected 0x01 DRAIN ACK after 21120B click, got {ack!r}"
            ps.close()
            assert btd_cmd(sock, "ping") == "ok pong"
            ok("direct PCM socket framing + DRAIN 0x01 ACK")

            # 5. Restart persistence (pins + route restored from bt-devices.conf)
            stop_btd(proc)
            proc = None
            assert not os.path.exists(sock) and not os.path.exists(pcm)
            ok("clean SIGTERM socket removal")

            proc, sock, pcm, state, rconf, logf = start_btd(tmp, hci_path)
            wait_for(lambda: "state=ON" in btd_cmd(sock, "status"))
            dmp3 = btd_cmd(sock, "dump")
            assert "C0:86:B3:BA:B8:1D" in dmp3 and "B8:84:11:08:47:8A" in dmp3, dmp3
            assert "D 1" in dmp3, dmp3
            ok("state persistence across restart")

            # 6. No emissions live enforcement + blocking on/scan
            with open(rconf, "w") as f:
                f.write("mode=none\n")
            wait_for(lambda: "state=OFF" in btd_cmd(sock, "status"), timeout=3.0)
            rep = btd_cmd(sock, "on")
            assert "err held by No emissions" in rep, rep
            rep2 = btd_cmd(sock, "scan")
            assert "err held by No emissions" in rep2, rep2
            ok("No emissions live auto-off and command block")

            # 7. Boondocking allows Bluetooth
            with open(rconf, "w") as f:
                f.write("mode=boondock\n")
            assert btd_cmd(sock, "on") == "ok on"
            wait_for(lambda: "state=ON" in btd_cmd(sock, "status"))
            ok("Boondocking allows Bluetooth")

            # 8. Manual off -> state=OFF
            assert btd_cmd(sock, "off") == "ok off"
            wait_for(lambda: "state=OFF" in btd_cmd(sock, "status"))
            ok("manual off")

            stop_btd(proc)
            proc = None

            # 9. Bluedroid bt_config.conf migration (keys imported silently, zero key material in log)
            bdconf = os.path.join(tmp, "bt_config.conf")
            fake_key = "0123456789abcdef0123456789abcdef"
            with open(bdconf, "w") as f:
                f.write(
                    "[b8:84:11:08:47:8a]\n"
                    "Name = OpenRun by Shokz\n"
                    "DevClass = 2360324\n"
                    f"LinkKey = {fake_key}\n"
                    "LinkKeyType = 4\n\n"
                    "[34:88:5d:bf:ec:b8]\n"
                    "Name = Keys-To-Go\n"
                    "DevClass = 9536\n"
                    "Service = 00001124-0000-1000-8000-00805f9b34fb\n"
                    "LinkKey = fedcba9876543210fedcba9876543210\n"
                    "LinkKeyType = 5\n"
                )
            proc, sock, pcm, state, rconf, logf = start_btd(tmp, hci_path, extra=("--bluedroid-conf", bdconf))
            wait_for(lambda: "state=ON" in btd_cmd(sock, "status"))
            dmp4 = btd_cmd(sock, "dump")
            assert "P B8:84:11:08:47:8A 0 0 240404 0 OpenRun by Shokz" in dmp4, dmp4
            assert "P 34:88:5D:BF:EC:B8 0 0 002540 1 Keys-To-Go" in dmp4, dmp4
            log_txt = open(logf).read()
            assert fake_key not in log_txt and "fedcba9876543210" not in log_txt, log_txt
            ok("Bluedroid bt_config.conf migration (keys never logged)")

            # 9b. Who may link and pair: the radio answers pages whenever it is on, so a device nobody paired is refused
            #     at the link, and a new key is made only with the address a `pair` command named
            def le(a):
                return bytes.fromhex(a.replace(":", ""))[::-1]

            stranger, known, wanted = "AA:BB:CC:00:00:01", "B8:84:11:08:47:8A", "AA:BB:CC:00:00:02"
            n0 = len(hci.cmds)
            hci.inject(0x04, le(stranger) + bytes([0x04, 0x04, 0x24]) + b"\x01")   # Connection Request (ACL)
            wait_for(lambda: hci.sent(0x040A, n0))
            assert hci.sent(0x040A, n0)[0][:6] == le(stranger) and not hci.sent(0x0409, n0), hci.cmds[n0:]
            assert f"incoming link from {stranger} refused" in open(logf).read()
            ok("a link from a device nobody paired is refused")

            n1 = len(hci.cmds)
            hci.inject(0x04, le(known) + bytes([0x04, 0x04, 0x24]) + b"\x01")
            wait_for(lambda: hci.sent(0x0409, n1))
            assert hci.sent(0x0409, n1)[0][:6] == le(known) and not hci.sent(0x040A, n1), hci.cmds[n1:]
            hci.inject(0x03, struct.pack("<BH", 0, 0x0033) + le(known) + b"\x01\x00")   # Connection Complete
            time.sleep(0.2)
            n2 = len(hci.cmds)
            hci.inject(0x31, le(known))                                 # IO Capability Request: a new pairing
            wait_for(lambda: hci.sent(0x0434, n2))                      # ... Negative Reply
            assert not hci.sent(0x042B, n2), hci.cmds[n2:]
            hci.inject(0x33, le(known) + struct.pack("<I", 123456))     # User Confirmation Request
            wait_for(lambda: hci.sent(0x042D, n2))                      # ... Negative Reply
            assert not hci.sent(0x042C, n2), hci.cmds[n2:]
            hci.inject(0x16, le(known))                                 # PIN Code Request
            wait_for(lambda: hci.sent(0x040E, n2))                      # ... Negative Reply
            assert not hci.sent(0x040D, n2), hci.cmds[n2:]
            assert f"pairing with {known} refused" in open(logf).read()
            ok("a paired device links, but no new key is made unasked (SSP and PIN)")

            n3 = len(hci.cmds)
            assert btd_cmd(sock, "pair", wanted).startswith("ok connecting"), "pair"
            hci.inject(0x03, struct.pack("<BH", 0, 0x0034) + le(wanted) + b"\x01\x00")
            time.sleep(0.2)
            hci.inject(0x31, le(wanted))
            wait_for(lambda: hci.sent(0x042B, n3))                      # IO Capability Request Reply
            hci.inject(0x33, le(wanted) + struct.pack("<I", 654321))
            wait_for(lambda: hci.sent(0x042C, n3))                      # User Confirmation Request Reply
            assert not hci.sent(0x0434, n3) and not hci.sent(0x042D, n3), hci.cmds[n3:]
            ok("the address a pair command named may pair")
            assert btd_cmd(sock, "disconnect", "all") == "ok disconnected"
            for h in (0x0033, 0x0034):
                hci.inject(0x05, struct.pack("<BHB", 0, h, 0x13))   # Disconnection Complete
            time.sleep(0.2)

            # 10. BLE GATT Client bridge (ble scan -> adv event with Bitchat UUID -> scan-stop -> disconnect)
            sub_ble = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            sub_ble.connect(sock)
            sub_ble.settimeout(2.0)
            sub_ble.sendall(b"subscribe\n")
            assert "ok subscribed" in sub_ble.recv(4096).decode()
            assert btd_cmd(sock, "ble", "scan") == "ok ble scanning"
            ble_ev = ""
            end_t = time.time() + 2.0
            while time.time() < end_t and "event ble adv " not in ble_ev:
                r, _, _ = select.select([sub_ble], [], [], 0.2)
                if r:
                    ble_ev += sub_ble.recv(4096).decode()
            sub_ble.close()
            assert "event ble adv AA:BB:CC:DD:EE:FF 1 -55 11075c4b3a2c1d8e3f9b5a4c9e4a2d5e7bf4" in ble_ev, ble_ev
            assert btd_cmd(sock, "ble", "scan-stop") == "ok ble scan-stopped"
            assert btd_cmd(sock, "ble", "disconnect") == "ok ble disconnected"
            ok("BLE scan + Bitchat UUID advertising event bridge")

            # 11. Live cyberslate-host <-> cyberslate-btd-host Settings > Bluetooth UI integration
            if os.path.exists(CYBERSLATE_HOST):
                sys.path.insert(0, os.path.join(ROOT, "tests"))
                import drive

                ui_dir = os.path.join(tmp, "ui")
                home = os.path.join(ui_dir, "home")
                shutil.copytree(os.path.join(ROOT, "tools/shots-seed"), home)
                os.makedirs(os.path.join(home, "logs"), exist_ok=True)
                log_ui = os.path.join(home, "logs/cyberslate.txt")
                touch_fifo = os.path.join(ui_dir, "touch.ev")
                os.mkfifo(touch_fifo)
                env_ui = dict(
                    os.environ,
                    CYBERSLATE_HOME=home,
                    CYBERSLATE_DIR=drive.cs_dir(ROOT),
                    CYBERSLATE_SECRETS=os.path.join(ui_dir, "sec"),
                    CYBERSLATE_STORAGE_TEST="1",
                    CYBERSLATE_LOG=log_ui,
                    CYBERSLATE_SCREEN="1072x1448@300",
                    CYBERSLATE_EVDEV="1",
                    CYBERSLATE_TOUCH=touch_fifo,
                    CYBERSLATE_BTD_SOCK=sock,
                )
                ap = subprocess.Popen([CYBERSLATE_HOST, "bluetooth"], env=env_ui,
                                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                tfd = os.open(touch_fifo, os.O_WRONLY)

                def ev_tap(dx, dy, wait_s=0.45):
                    px, py = round(dx * 1072 / 758.0), round(dy * 1448 / 1024.0)
                    EV_SYN, SYN_REPORT, EV_ABS = 0, 0, 3
                    SLOT, X, Y, TID = 0x2F, 0x35, 0x36, 0x39
                    evs = [(EV_ABS, SLOT, 0), (EV_ABS, TID, 77), (EV_ABS, X, px), (EV_ABS, Y, py), (EV_SYN, SYN_REPORT, 0)]
                    os.write(tfd, b"".join(struct.pack("<IIHHi", 30, 0, t, c, v) for t, c, v in evs))
                    time.sleep(0.05)
                    evs2 = [(EV_ABS, SLOT, 0), (EV_ABS, TID, -1), (EV_SYN, SYN_REPORT, 0)]
                    os.write(tfd, b"".join(struct.pack("<IIHHi", 30, 50000, t, c, v) for t, c, v in evs2))
                    time.sleep(wait_s)

                try:
                    wait_for(lambda: os.path.exists(log_ui) and "evdev: reading" in open(log_ui, errors="replace").read(), timeout=4.0)
                    time.sleep(0.3)
                    # Toggle BT switch OFF (top-right pill switch inside top card: x=654, y=148)
                    ev_tap(654, 148, wait_s=0.3)
                    wait_for(lambda: "state=OFF" in btd_cmd(sock, "status"), timeout=3.0)
                    time.sleep(1.1)  # let bt_screen_tick() refresh st=0 in host mode (no Linux radio watcher)
                    # Toggle BT switch back ON
                    ev_tap(654, 148, wait_s=0.3)
                    wait_for(lambda: "state=ON" in btd_cmd(sock, "status"), timeout=3.0)
                    time.sleep(1.1)  # let bt_screen_tick() refresh st=1 before row tap
                    # Tap left slot-pin area of first paired row (OpenRun by Shokz, y=312..404, center y=358):
                    # Currently pinned to slot #2 from test #3 -> tap cycles #2 -> unpinned -> tap again -> #1
                    ev_tap(120, 358, wait_s=0.4)
                    wait_for(lambda: "L 2 - 0 0 0 -1 -1 0 - -" in btd_cmd(sock, "dump"), timeout=3.0)
                    ev_tap(120, 358, wait_s=0.4)
                    wait_for(lambda: "L 1 - 0 0 0 -1 -1 0 B8:84:11:08:47:8A -" in btd_cmd(sock, "dump"), timeout=3.0)
                    ok("live cyberslate-host Settings > Bluetooth toggle + slot pin")
                finally:
                    os.close(tfd)
                    ap.terminate()
                    try:
                        ap.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        ap.kill()
                        ap.wait()

            stop_btd(proc)
            proc = None

            # 12. Live Python SDK dual-headset primitives (app.headsets(), speak/play/tone to=, record slot=)
            if os.path.exists(CYBERSLATE_HOST):
                sys.path.insert(0, os.path.join(ROOT, "tests"))
                import drive

                fake_sock = os.path.join(tmp, "fake-dual-btd.sock")
                stop_fake = threading.Event()
                fsrv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                fsrv.bind(fake_sock)
                fsrv.listen(8)
                fsrv.setblocking(False)
                subs = []

                def fake_btd_loop():
                    while not stop_fake.is_set():
                        r, _, _ = select.select([fsrv], [], [], 0.05)
                        if not r:
                            continue
                        try:
                            c, _ = fsrv.accept()
                        except OSError:
                            continue
                        try:
                            c.settimeout(0.5)
                            req = c.recv(1024).decode(errors="replace").strip()
                            if req == "subscribe":
                                c.sendall(b"ok subscribed\nevent state CONNECTED nconn=2\n")
                                subs.append(c)
                                continue
                            elif req == "status":
                                c.sendall(b"ok radio=1 state=CONNECTED route=both sco=2 codec=2 nconn=2 slot1=B8:84:11:08:47:8A slot2=C0:86:B3:BA:B8:1D\n")
                            elif req == "dump":
                                c.sendall(
                                    b"R 1\nS 2\nD both\nM 2 2\n"
                                    b"L 1 B8:84:11:08:47:8A 1 1 1 90 80 0 B8:84:11:08:47:8A OpenRun by Shokz\n"
                                    b"L 2 C0:86:B3:BA:B8:1D 1 1 1 64 60 1 C0:86:B3:BA:B8:1D OpenMove by Shokz\n"
                                    b"END\n"
                                )
                            else:
                                c.sendall(b"ok\n")
                        except OSError:
                            pass
                        try:
                            c.close()
                        except OSError:
                            pass

                fthr = threading.Thread(target=fake_btd_loop, daemon=True)
                fthr.start()

                sdk_dir = os.path.join(tmp, "sdk")
                home = os.path.join(sdk_dir, "home")
                kdir = os.path.join(sdk_dir, "kdir")
                shutil.copytree(os.path.join(ROOT, "tools/shots-seed"), home)
                os.makedirs(os.path.join(home, "logs"), exist_ok=True)
                os.makedirs(kdir, exist_ok=True)
                real_kdir = drive.cs_dir(ROOT)
                for sub in os.listdir(real_kdir):
                    if sub != "vibe":
                        os.symlink(os.path.join(real_kdir, sub), os.path.join(kdir, sub))
                vdir = os.path.join(kdir, "vibe", "dualsdk")
                ddir = os.path.join(home, "dualsdk")
                os.makedirs(vdir, exist_ok=True)
                with open(os.path.join(vdir, "app.json"), "w") as af:
                    json.dump({"name": "DualSDK", "what": "test", "by": "test", "shows": "test"}, af)
                tts_log = os.path.join(sdk_dir, "tts.log")
                play_log = os.path.join(sdk_dir, "play.log")
                tone_log = os.path.join(sdk_dir, "tone.log")
                mic_log = os.path.join(sdk_dir, "mic.log")

                with open(os.path.join(vdir, "main.py"), "w") as mf:
                    mf.write(
                        "import json, os, struct, slate\n"
                        f"TTS_LOG = {tts_log!r}\n"
                        f"PLAY_LOG = {play_log!r}\n"
                        f"TONE_LOG = {tone_log!r}\n"
                        "def has(path, needle):\n"
                        "    try:\n"
                        "        return needle in open(path).read()\n"
                        "    except OSError:\n"
                        "        return False\n"
                        "class S(slate.Screen):\n"
                        "    def enter(self):\n"
                        "        hs = self.app.headsets()\n"
                        "        with open(os.path.join(self.app.data, 'headsets.json'), 'w') as f:\n"
                        "            json.dump(hs, f)\n"
                        "        self.wav = os.path.join(self.app.data, 'clip.wav')\n"
                        "        with open(self.wav, 'wb') as wf:\n"
                        "            wf.write(b'RIFF' + struct.pack('<I', 36) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 0))\n"
                        "        self.step = 0\n"
                        "        self.app.speak('Hello slot one.', to=1)\n"
                        "        self.app.after(0.1, self._advance)\n"
                        "    def _advance(self):\n"
                        "        if self.step == 0:\n"
                        "            if has(TTS_LOG, 'route 1'):\n"
                        "                self.step = 1\n"
                        "                self.app.play(self.wav, to=2)\n"
                        "            self.app.after(0.1, self._advance)\n"
                        "        elif self.step == 1:\n"
                        "            if has(PLAY_LOG, 'route 2'):\n"
                        "                self.step = 2\n"
                        "                self.app.tone_route(1)\n"
                        "                self.app.note(440, 80)\n"
                        "            self.app.after(0.1, self._advance)\n"
                        "        elif self.step == 2:\n"
                        "            if has(TONE_LOG, 'route 1'):\n"
                        "                self.step = 3\n"
                        "                self.app.record(os.path.join(self.app.data, 'rec.wav'), lambda w, v: None, slot=2)\n"
                        "                return\n"
                        "            self.app.after(0.1, self._advance)\n"
                        "    def draw(self, d):\n"
                        "        d.header('DualSDK')\n"
                        "app = slate.App('dualsdk', S)\n"
                        "if __name__ == '__main__': app.run()\n"
                    )

                def mk_helper(name, body):
                    p = os.path.join(sdk_dir, name)
                    with open(p, "w") as f:
                        f.write("#!/bin/sh\n" + body)
                    os.chmod(p, 0o755)
                    return p

                ftts = mk_helper("ftts", f'echo ready; echo "out 1 OpenRun"; while IFS= read -r l; do echo "$l" >> "{tts_log}"; done\n')
                fplay = mk_helper("fplay", f'echo "out 1 OpenMove"; while IFS= read -r l; do echo "$l" >> "{play_log}"; done\n')
                ftone = mk_helper("ftone", f'while IFS= read -r l; do echo "$l" >> "{tone_log}"; done\n')
                fmic = mk_helper("fmic", f'echo "SCO_SLOT=${{SCO_SLOT:-}}" >> "{mic_log}"; echo rec; echo "done 0.1"\n')

                touch_fifo = os.path.join(sdk_dir, "touch.ev")
                os.mkfifo(touch_fifo)
                tfd2 = os.open(touch_fifo, os.O_RDWR)
                env_sdk = dict(
                    os.environ,
                    CYBERSLATE_HOME=home,
                    CYBERSLATE_DIR=kdir,
                    CYBERSLATE_SECRETS=os.path.join(sdk_dir, "sec"),
                    CYBERSLATE_STORAGE_TEST="1",
                    CYBERSLATE_LOG=os.path.join(home, "logs/cyberslate.txt"),
                    CYBERSLATE_SCREEN="1072x1448@300",
                    CYBERSLATE_EVDEV="1",
                    CYBERSLATE_TOUCH=touch_fifo,
                    CYBERSLATE_BTD_SOCK=fake_sock,
                    CYBERSLATE_TTS_CMD=ftts,
                    CYBERSLATE_PLAY_CMD=fplay,
                    CYBERSLATE_TONE_CMD=ftone,
                    CYBERSLATE_MIC_CMD=fmic,
                )
                ap2 = subprocess.Popen([CYBERSLATE_HOST, "dualsdk"], env=env_sdk,
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                try:
                    hs_path = os.path.join(ddir, "headsets.json")
                    try:
                        wait_for(lambda: os.path.exists(hs_path) and os.path.exists(tts_log) and os.path.exists(play_log) and os.path.exists(tone_log) and os.path.exists(mic_log), timeout=10.0)
                    except AssertionError:
                        kl = open(os.path.join(home, "logs/cyberslate.txt"), errors="replace").read() if os.path.exists(os.path.join(home, "logs/cyberslate.txt")) else ""
                        pl = open(os.path.join(home, "logs/pyapp-dualsdk.txt"), errors="replace").read() if os.path.exists(os.path.join(home, "logs/pyapp-dualsdk.txt")) else ""
                        raise AssertionError(f"sdk timeout: hs={os.path.exists(hs_path)} tts={os.path.exists(tts_log)} play={os.path.exists(play_log)} tone={os.path.exists(tone_log)} mic={os.path.exists(mic_log)}\nkapps:\n{kl[-800:]}\npyapp:\n{pl[-800:]}")
                    time.sleep(0.2)
                    hs = json.load(open(hs_path))
                    assert len(hs) == 2, hs
                    assert hs[0]["slot"] == 1 and hs[0]["name"] == "OpenRun by Shokz" and hs[0]["batt"] == 80 and hs[0]["vol"] == 71 and hs[0]["mic"] is False, hs[0]
                    assert hs[1]["slot"] == 2 and hs[1]["name"] == "OpenMove by Shokz" and hs[1]["batt"] == 60 and hs[1]["vol"] == 50 and hs[1]["charging"] is True and hs[1]["mic"] is True, hs[1]
                    assert "route 1" in open(tts_log).read(), open(tts_log).read()
                    assert "route 2" in open(play_log).read(), open(play_log).read()
                    assert "route 1" in open(tone_log).read(), open(tone_log).read()
                    assert "SCO_SLOT=2" in open(mic_log).read(), open(mic_log).read()
                    ok("Python SDK dual-headset (headsets, speak/play/tone to=, record slot=)")
                finally:
                    os.close(tfd2)
                    ap2.terminate()
                    try:
                        ap2.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        ap2.kill()
                        ap2.wait()
                    stop_fake.set()
                    fthr.join(timeout=2)
                    for sc in subs:
                        try:
                            sc.close()
                        except OSError:
                            pass
                    fsrv.close()
                    if os.path.exists(fake_sock):
                        os.unlink(fake_sock)
            # 12. mode=no-emissions live enforcement and built-in bt_idle_min auto-off
            if proc is not None:
                stop_btd(proc)
                proc = None
            with open(rconf, "w") as f:
                f.write("mode=\n")
            proc, sock, pcm, state, rconf, logf = start_btd(tmp, hci_path)
            wait_for(lambda: "state=ON" in btd_cmd(sock, "status"), timeout=3.0)
            with open(rconf, "w") as f:
                f.write("mode=no-emissions\n")
            wait_for(lambda: "state=OFF" in btd_cmd(sock, "status"), timeout=3.0)
            ok("mode=no-emissions turns Bluetooth off live inside cyberslate-btd")
            stop_btd(proc)
            proc = None
            with open(rconf, "w") as f:
                f.write("mode=\nbt_idle_min=1\n")
            os.environ["CYBERSLATE_BTD_IDLE_S"] = "1"
            try:
                proc, sock, pcm, state, rconf, logf = start_btd(tmp, hci_path)
                wait_for(lambda: "state=ON" in btd_cmd(sock, "status"), timeout=3.0)
                wait_for(lambda: "state=OFF" in btd_cmd(sock, "status"), timeout=4.0)
                ok("bt_idle_min auto-turns Bluetooth off when idle inside cyberslate-btd")
            finally:
                os.environ.pop("CYBERSLATE_BTD_IDLE_S", None)

            # 13. Across a sleep: the daemon hears the power daemon itself (src/daemons/power_hear.h); no shell runs
            stop_btd(proc)
            proc = None
            with open(rconf, "w") as f:
                f.write("mode=\n")
            sys.path.insert(0, os.path.join(ROOT, "tests"))
            from powerd_fixture import Powerd
            power = Powerd(extra_env={"CYBERSLATE_POWERD_SUSPEND_DELAY_MS": "900", "CYBERSLATE_POWERD_RTS_GRACE_MS": "60000"})
            os.environ["CYBERSLATE_POWERD_SOCK"] = power.sock_path
            open(logf, "w").close()
            try:
                proc, sock, pcm, state, rconf, logf = start_btd(tmp, hci_path)
                said = lambda words: open(logf).read().count(words)
                is_on = lambda: "radio=1 state=ON" in btd_cmd(sock, "status")
                is_off = lambda: "radio=0 state=OFF" in btd_cmd(sock, "status")

                def countdown():
                    e = len(power.events)
                    power.cmd("sleep")
                    assert power.wait_event("readyToSuspend", 5.0, e), power.events

                wait_for(lambda: is_on() and said("hearing the power daemon") == 1)
                e = len(power.events)
                power.cmd("sleep")
                assert power.wait_event("sleep", 2.0, e)
                time.sleep(0.2)
                power.cmd("wake")
                time.sleep(1.5)
                assert is_on() and said("btd: radio off") == 0 and not power.wait_event("readyToSuspend", 0.1, e), open(logf).read()
                ok("a sleep woken before the suspend's countdown never switches Bluetooth")

                for _ in range(2):
                    countdown()
                    wait_for(is_off)
                    power.cmd("wake")
                    wait_for(is_on)
                countdown()
                power.cmd("wake")   # (right behind the countdown: the controller may still be going off)
                wait_for(lambda: said("btd: radio off") == 3 and is_on())
                ok("off at the suspend's countdown, on at the wake")

                btd_cmd(sock, "off")
                wait_for(is_off)
                countdown()
                wait_for(lambda: said("asleep: the radio was off") == 1)
                power.cmd("wake")
                time.sleep(1.0)
                assert is_off() and said("on again") == 3, open(logf).read()
                ok("Bluetooth that was off before the sleep stays off at the wake")

                btd_cmd(sock, "on")
                wait_for(is_on)
                countdown()
                wait_for(is_off)
                with open(rconf, "w") as f:
                    f.write("mode=no-emissions\n")
                power.cmd("wake")
                wait_for(lambda: said("the wake: not put back: held by No emissions") == 1)
                assert is_off()
                with open(rconf, "w") as f:
                    f.write("mode=\n")
                btd_cmd(sock, "on")
                wait_for(is_on)
                ok("No emissions set in the sleep: not put back")

                power.restart()
                wait_for(lambda: said("hearing the power daemon") == 2)
                countdown()
                wait_for(is_off)
                power.cmd("wake")
                wait_for(is_on)
                countdown()
                wait_for(is_off)
                power.restart()   # (awake as it starts, with no wake to say)
                wait_for(is_on)
                wait_for(lambda: said("hearing the power daemon") == 3)
                countdown()
                wait_for(is_off)
                power.p.kill()
                power.p.wait()
                wait_for(is_on)
                ok("the power daemon started again is heard again; gone in the middle of a sleep, Bluetooth is put back")
                stop_btd(proc)
                proc = None

                os.environ["CYBERSLATE_POWERD_SOCK"] = os.path.join(tmp, "no-powerd.sock")
                open(logf, "w").close()
                proc, sock, pcm, state, rconf, logf = start_btd(tmp, hci_path)
                wait_for(is_on)
                time.sleep(2.5)
                assert is_on() and said("no power daemon to hear") == 1 and said("btd: radio off") == 0, open(logf).read()
                ok("no power daemon there: said once, and nothing switched")
            finally:
                os.environ.pop("CYBERSLATE_POWERD_SOCK", None)
                power.close()

        finally:
            if proc is not None:
                stop_btd(proc)
            hci.close()

    print(f"btd-test: ok ({passed}/{passed})")


if __name__ == "__main__":
    main()
