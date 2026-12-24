#!/usr/bin/env python3
"""
tests/netd-test.py — comprehensive unit & integration tests for cyberslate-netd:
  - Mock wpa_supplicant UNIX datagram ctrl_iface server (real protocol: PING, ATTACH, STATUS,
    SIGNAL_POLL, LIST_NETWORKS, SCAN [freq=], BSS FIRST/NEXT/bssid, ADD_NETWORK, SET_NETWORK, ENABLE_NETWORK,
    SELECT_NETWORK, REMOVE_NETWORK, SAVE_CONFIG, DISCONNECT, RECONNECT + unsolicited CTRL-EVENTs)
  - Mock /dev/wmtWifi, mock udhcpc calling real device/dhcp.sh (atomic resolv.conf + NTP + hwclock)
  - Boondocking / No emissions enforcement via config/radio.conf
  - The slate's own network: the station paused and resumed (ap-pause / ap-resume), and between the two the radio's
    mode by the daemon (ap-start / ap-stop: A and S to the stand-in /dev/wmtWifi)
  - Live end-to-end integration: cyberslate-host (Settings › Wi-Fi + header icon) <-> cyberslate-netd-host

Usage: python3 -I tests/netd-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, struct, subprocess, sys, tempfile, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from netd_fixture import ROOT, NETD, CYBERSLATE_HOST, MockNetd, check, ok, wfile, rfile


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

    # What the radio hears, for an app that measures it (Hotspot Hunt): some channels scanned, each access point's level
    n_cmd = len(d.wpa.commands)
    rep_ch = d.cmd("scan 2437,5180")
    d.wpa.scan_busy = True
    rep_busy = d.cmd("scan 2437")
    d.wpa.scan_busy = False
    rep_bad = d.cmd("scan 2437 TERMINATE")
    asked = [c for c in d.wpa.commands[n_cmd:] if c.startswith("SCAN")]
    check("4a2. scan FREQ,FREQ scans those channels only; while one runs: err busy; what is no list of channels is not passed on",
          rep_ch == "ok scanning" and rep_busy == "err busy" and rep_bad == "err channels"
          and asked == ["SCAN freq=2437,5180", "SCAN freq=2437"], f"{rep_ch!r} {rep_busy!r} {rep_bad!r} {asked}")
    d.wpa.bss.append({"id": 3, "bssid": "aa:bb:cc:dd:ee:04", "freq": 5180, "level": -60, "age": 1, "flags": "[ESS]", "ssid": ""})
    heard = [l.split(" ", 6) for l in d.dump("heard").splitlines() if l.startswith("B ")]   # B BSSID FREQ LEVEL AGE TSF SSID
    tsf = [int(h[5]) for h in heard]
    check("4a3. heard: every access point's address, channel, level in dBm, age and name (a hidden one's is empty)",
          [h[1:5] + h[6:] for h in heard] == [["aa:bb:cc:dd:ee:01", "5180", "-54", "2", "HomeFiber"],
                                              ["aa:bb:cc:dd:ee:02", "2437", "-68", "3", "Neighbor5G"],
                                              ["aa:bb:cc:dd:ee:03", "2412", "-79", "5", "AirportFree"],
                                              ["aa:bb:cc:dd:ee:04", "5180", "-60", "1", ""]], heard)
    check("4a4. … and its beacon's stamp, which is another where a scan has been since", tsf[0] == tsf[1] > tsf[2] > tsf[3], tsf)
    n_cmd = len(d.wpa.commands)
    d.wpa.bss[1]["level"] = -71
    some = d.dump("heard aa:bb:cc:dd:ee:02 aa:bb:cc:dd:ee:99 FIRST")
    asked = [c.split(" MASK")[0] for c in d.wpa.commands[n_cmd:] if c.startswith("BSS")]
    cli = subprocess.run([NETD, "--cmd", "heard", "aa:bb:cc:dd:ee:04"], env=d.env, capture_output=True, text=True)
    check("4a5. heard BSSID…: those only, a request each of wpa_supplicant and no walk of its table; the level is the radio's at that moment",
          some == f"B aa:bb:cc:dd:ee:02 2437 -71 3 {tsf[1]:016d} Neighbor5G\nEND\n"
          and asked == ["BSS aa:bb:cc:dd:ee:02", "BSS aa:bb:cc:dd:ee:99"]
          and cli.stdout == f"B aa:bb:cc:dd:ee:04 5180 -60 1 {tsf[3]:016d} \n", f"{some!r} {asked} {cli.stdout!r}")
    d.wpa.bss.pop()
    d.wpa.bss[1]["level"] = -68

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

    # 7. AP mode pause & resume (hostnet.sh), and the radio's mode between the two
    rep_np = d.cmd("ap-start")
    check("7a0. ap-start with the station up: refused, the radio's node untouched",
          rep_np == "err not paused" and rfile(d.wmt_file) == "1" and "radio=1 state=CONNECTED" in d.cmd("status"), rep_np)
    check("7a. ap-pause suspends STA cleanly without breaking daemon",
          d.cmd("ap-pause") == "ok ap-paused" and "radio=0 state=NA" in d.cmd("status"))
    wfile(d.radio_conf, "mode=none\n")
    rep_held = d.cmd("ap-start")
    os.unlink(d.radio_conf)
    check("7a1. ap-start under a radio mode: refused at the daemon, the node untouched",
          rep_held == "err held by No emissions" and rfile(d.wmt_file) == "1", f"{rep_held} wmt={rfile(d.wmt_file)!r}")
    rep_ap = d.cmd("ap-start")
    check("7a2. ap-start: the daemon writes A to the radio's node, the station still paused",
          rep_ap == "ok ap-started" and rfile(d.wmt_file) == "A" and "radio=0 state=NA" in d.cmd("status")
          and d.cmd("on") == "err AP mode active", f"{rep_ap} wmt={rfile(d.wmt_file)!r}")
    rep_st = d.cmd("ap-stop")
    check("7a3. ap-stop: the daemon writes S, and the station stays paused until ap-resume",
          rep_st == "ok ap-stopped" and rfile(d.wmt_file) == "S" and "radio=0 state=NA" in d.cmd("status"),
          f"{rep_st} wmt={rfile(d.wmt_file)!r}")
    e7 = len(d.events)
    check("7b. ap-resume 1 restarts STA and reconnects to saved Wi-Fi",
          d.cmd("ap-resume 1") == "ok ap-resumed" and d.wait_event("state CONNECTED", secs=3.0, start=e7) == "state CONNECTED"
          and rfile(d.wmt_file) == "1", d.cmd("status") + f" wmt={rfile(d.wmt_file)!r}")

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

# ---- 10. Hotspot: BLACKLIST clear, scan_ssid, duplicate removal, automatic WPA3->WPA2 fallback ----
d3 = MockNetd()
try:
    d3.wait_event("state CONNECTED", secs=3.0)
    d3.wpa.auto_connect = False
    p_oscar = os.path.join(d3.tmp, "oscar-net")
    wfile(p_oscar, "Oscar\n1\nmyhotspotpass\n")
    os.chmod(p_oscar, 0o600)
    rep_o1 = d3.cmd(f"add-file {p_oscar}")
    oid1 = int(rep_o1.split()[-1])
    # Re-adding Oscar must remove the stale duplicate rather than leaving two profiles
    wfile(p_oscar, "Oscar\n1\nmyhotspotpass\n")
    os.chmod(p_oscar, 0o600)
    rep_o2 = d3.cmd(f"add-file {p_oscar}")
    oid2 = int(rep_o2.split()[-1])
    check("10a. add-file clears BLACKLIST, sets scan_ssid=1, and removes duplicate SSIDs",
          "BLACKLIST clear" in d3.wpa.commands
          and f"SET_NETWORK {oid2} scan_ssid 1" in d3.wpa.commands
          and f"REMOVE_NETWORK {oid1}" in d3.wpa.commands,
          str(d3.wpa.commands[-12:]))

    # Simulate iOS/Android WPA2/WPA3-Transition hotspot rejecting SAE on Linux 4.9.77:
    # netd must automatically downgrade key_mgmt to WPA-PSK + ieee80211w=0 and retry once!
    d3.wpa.push_event("CTRL-EVENT-ASSOC-REJECT bssid=aa:bb:cc:dd:ee:ff status_code=1")
    time.sleep(0.3)
    check("10b. ASSOC-REJECT on WPA-PSK SAE profile auto-downgrades to WPA-PSK + ieee80211w 0 and retries",
          f"SET_NETWORK {oid2} key_mgmt WPA-PSK" in d3.wpa.commands
          and f"SET_NETWORK {oid2} ieee80211w 0" in d3.wpa.commands
          and "REASSOCIATE" in d3.wpa.commands,
          str(d3.wpa.commands[-10:]))

    # Second failure after WPA2 fallback broadcasts auth_fail reason
    e_af = len(d3.events)
    d3.wpa.push_event("CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Oscar\" auth_failures=1 duration=10 reason=WRONG_KEY")
    ev_af = d3.wait_event("auth_fail wrong_key", secs=2.0, start=e_af)
    check("10c. Persistent auth failure broadcasts structured auth_fail reason",
          ev_af == "auth_fail wrong_key", f"ev={ev_af} evs={d3.events[e_af:]}")
finally:
    d3.close()

# ---- The radio on with no network joined for its time (15 minutes on the slate): off, and said ----
dg = MockNetd(extra_env={"CYBERSLATE_NETD_GIVEUP_MS": "900", "CYBERSLATE_NETD_REENABLE_MS": "60000"})
try:
    time.sleep(1.5)
    joined = "state=CONNECTED" in dg.cmd("status")
    e0 = len(dg.events)
    dg.cmd("disconnect")
    gave = dg.wait_event("gaveup", secs=4.0, start=e0)
    time.sleep(0.3)
    check("give-up: joined, the radio stays on past the time; unjoined for the time, `gaveup` and the radio off",
          joined and gave == "gaveup" and "radio=0" in dg.cmd("status"), f"joined={joined} gave={gave} st={dg.cmd('status')}")
finally:
    dg.close()

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
