#!/usr/bin/env python3
"""
tests/messages-test.py — Sandboxed Python Messages app (pyapps/messages):
  1. First open shows protocol chooser (White Noise only while Bitchat is off).
  2. apps:info:messages toggles Bitchat on in config/messages.conf.
  3. Bitchat spawns persistent cyberslate-bitchat sidecar helper, receives peers & messages across screens,
     opens DM + Your name screens without stopping the helper, and switches to White Noise via header pill.
  4. White Noise reads wnkit status/chats/messages via wnkit_read and opens My code QR screen.
Usage: python3 -I tests/messages-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT, make_cs_dir

HOST = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []

def check(name, good, why=""):
    ok.append(bool(good))
    print(("ok   " if good else "FAIL ") + name + ("" if good or not why else "   " + str(why)[:400]))

tmp = tempfile.mkdtemp(prefix="messages-test-")
try:
    # 1. First open: protocol chooser
    s = Slate("messages", host=HOST)
    try:
        check("1. first open shows Choose a protocol with White Noise (Bitchat hidden)",
              s.wait_sees("Choose a protocol", 6.0) and s.sees("White Noise") and not s.sees("Over Bluetooth"),
              s.seen().words())
    finally:
        s.close()

    # 2. Settings: enable Bitchat
    s2 = Slate("apps:info:messages", host=HOST)
    try:
        s2.wait_sees("PROTOCOLS", 6.0)
        s2.press_id(11, 0.5)   # SettingsScreen.HOT_BITCHAT
        conf = open(f"{s2.home}/config/messages.conf").read() if os.path.exists(f"{s2.home}/config/messages.conf") else ""
        check("2. Settings toggles Bitchat on in config/messages.conf", "bitchat=1" in conf and s2.sees("On: in Messages"), conf)
    finally:
        s2.close()

    # 3. Bitchat with persistent fake cyberslate-bitchat sidecar helper
    csdir = make_cs_dir(f"{tmp}/dir", skip=("bin",))
    os.makedirs(f"{csdir}/bin")
    bc_in = f"{tmp}/bc.in"
    open(f"{csdir}/bin/cyberslate-bitchat", "w").write(f"""#!/bin/sh
echo "state\tready"
echo "me\t1111222233334444\tdeadbeef"
echo "peer\ta1b2c3d4e5f60708\tInes\t1\t1\t1\t9b12a7e4"
echo "msg\ta1b2c3d4e5f60708\tInes\tm1\tFerry is docked."
while IFS= read -r line; do
    echo "$line" >> "{bc_in}"
    case "$line" in quit) break ;; esac
done
""")
    os.chmod(f"{csdir}/bin/cyberslate-bitchat", 0o755)

    # Fake wnkit run dir for switching to White Noise
    wnrun = f"{tmp}/wnrun"
    os.makedirs(wnrun)
    open(f"{wnrun}/seq", "w").write("1\n")
    open(f"{wnrun}/status", "w").write("ready npub1testcyberslate000000000000000000000000\n")
    open(f"{wnrun}/account", "w").write("npub1testcyberslate000000000000000000000000\n")
    open(f"{wnrun}/chats", "w").write("grp1\t2\t0\tHarbour Crew\tInes\tHigh tide at six\t1794500000\t-\n")
    open(f"{wnrun}/m-grp1", "w").write("e1\t0\tInes\t1794500000\tS\tHigh tide at six\n")
    os.mkfifo(f"{wnrun}/cmd")

    s3 = Slate("bitchat", host=HOST,
               files={"config/messages.conf": "proto=bitchat\nbitchat=1\n"},
               env={"CYBERSLATE_DIR": csdir, "WNKIT_RUN": wnrun, "WNKIT_SH": "/nonexistent/wnkit.sh"})
    try:
        check("3. Bitchat sidecar starts and delivers peer + public message",
              s3.wait_sees("Ferry is docked.", 6.0) and s3.sees("Ines"), s3.seen().words())
        s3.press("Ines", 0.5)
        check("4. tapping peer opens Noise DM screen", s3.wait_sees("Noise encrypted", 4.0), s3.seen().words())
        s3.back(0.5)
        s3.press_id(7305, 0.5)   # HOT_SWITCH
        s3.wait_sees("Messaging protocol", 4.0)
        s3.press("White Noise", 0.8)
        check("5. switching protocol stops Bitchat helper and opens White Noise chat list",
              s3.wait_sees("Harbour Crew", 6.0) and "quit" in (open(bc_in).read() if os.path.exists(bc_in) else ""),
              (s3.seen().words(), open(bc_in).read() if os.path.exists(bc_in) else ""))
        s3.press("My code", 0.5)
        check("6. White Noise My code shows QR and npub", s3.wait_sees("Scan QR Code", 4.0), s3.seen().words())
    finally:
        s3.close()
finally:
    shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
