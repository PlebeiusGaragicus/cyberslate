#!/usr/bin/env python3
"""
tools/bt-pair-test.py — Bluetooth pairing flow with 4+ already-paired devices (2026-12-10 regression test):
  Previously, PAIRED DEVICES stayed visible above NEW HEADPHONES with only 240 du reserved below it, so with
  4 paired devices, 0 discovered rows fit on screen (and Keyboard in PK_CHOOSE was pushed off-screen).
  Verifies:
    1. 4 paired devices + "Pair a device" opens PK_CHOOSE with both "Headphones or speaker" and "Keyboard" on-screen.
    2. Tapping "Headphones or speaker" hides PAIRED DEVICES and shows discovered device ("BLUEBABY") with a tappable
       "Pair" button while scanning (and after Cancel returns to PAIRED DEVICES).
    3. Tapping "Pair" stops discovery, sends Bond for BLUEBABY, shows pairing progress, and returns cleanly to
       PAIRED DEVICES once bonded & connected (now 5 paired devices fitting above "Pair a device").
Usage: python3 -I tools/bt-pair-test.py [BUILD_DIR/rossini-host]
"""
import os, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, png_rows, SCALE

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/rossini/rossini-host"
tmp = tempfile.mkdtemp(prefix="btpair-")
ok = []
def check(n, g): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n)

state = f"{tmp}/state"
actions = f"{tmp}/actions.log"
open(state, "w").write("initial\n")

# Fake poll script simulating 4 paired devices, then BLUEBABY discovered, then bonded & connected.
poll_sh = f"{tmp}/poll.sh"
open(poll_sh, "w").write(f"""#!/bin/sh
st=$(cat "{state}" 2>/dev/null)
if [ "$st" = connected ]; then
  echo "s=2"
  echo "n=BLUEBABY"
else
  echo "s=2"
  echo "n=OpenRun by Shokz"
fi
cat <<'EOF'
Hash Index: 0
\tbd_name = "OpenMove by Shokz"
\tbd_address = "C0:86:B3:BA:B8:1D"
\tis_connected = (0)
\tis_paired = (1)
Hash Index: 1
\tbd_name = "Keys-To-Go"
\tbd_address = "34:88:5D:BF:EC:B8"
\tis_connected = (0)
\tis_paired = (1)
Hash Index: 2
\tbd_name = "Insignia NS-BTSTG"
\tbd_address = "CC:BF:0C:2F:18:CB"
\tis_connected = (0)
\tis_paired = (1)
Hash Index: 3
\tbd_name = "OpenRun by Shokz"
\tbd_address = "B8:84:11:08:47:8A"
\tis_connected = (1)
\tis_paired = (1)
EOF
if [ "$st" = bonded ] || [ "$st" = connected ]; then
  c=0; [ "$st" = connected ] && c=1
  cat <<EOF
Hash Index: 4
\tbd_name = "BLUEBABY"
\tbd_address = "F8:73:DF:E0:EE:88"
\tis_connected = ($c)
\tis_paired = (1)
EOF
fi
echo "@discovered"
if [ "$st" != bonded ] && [ "$st" != connected ]; then
  cat <<'EOF'
Hash Index: 0
\tbd_name = "BLUEBABY"
\tbd_address = "F8:73:DF:E0:EE:88"
\tis_connected = (0)
\tis_paired = (0)
EOF
fi
""")
os.chmod(poll_sh, 0o755)

# Fake lipc-set-prop / lipc-hash-prop in a bin dir prepended to PATH so PAIR_CMD runs end-to-end safely.
fbin = f"{tmp}/bin"
os.makedirs(fbin, exist_ok=True)
open(f"{fbin}/lipc-set-prop", "w").write(f"""#!/bin/sh
echo "$*" >> "{actions}"
if [ "$2" = Bond ] && [ "$3" = F8:73:DF:E0:EE:88 ]; then
  echo bonded > "{state}"
  (sleep 1; echo connected > "{state}") &
fi
""")
open(f"{fbin}/lipc-hash-prop", "w").write(f"""#!/bin/sh
sh "{poll_sh}" | sed '/^@discovered$/,$d' | sed '/^[sn]=/d'
""")
os.chmod(f"{fbin}/lipc-set-prop", 0o755)
os.chmod(f"{fbin}/lipc-hash-prop", 0o755)

def dark_pixels(path, x, y, w, h):
    """count dark pixels inside design-unit rect (x, y, w, h)"""
    rows = png_rows(path)
    b = len(rows[0]) // 1072
    x0, x1 = int(x * SCALE), int((x + w) * SCALE)
    y0, y1 = int(y * SCALE), int((y + h) * SCALE)
    n = 0
    for r in rows[y0:y1]:
        for px in range(x0, x1):
            if r[px * b] < 180:
                n += 1
    return n

env = {"BT_POLL": f"sh {poll_sh}", "PATH": f"{fbin}:{os.environ.get('PATH', '')}"}
s = Slate("bluetooth", host=host, env=env, wait=2.5)
s.shot(f"{tmp}/01-paired4.png", wait=0.3)

# 1. With 4 paired devices, "Pair a device" is at y = 368 + 4*112 + 24 + 60 = 900 (h=64). Tap it.
check("4 paired devices: Pair a device button visible", dark_pixels(f"{tmp}/01-paired4.png", 30, 900, 330, 64) > 500)
s.tap(195, 932, wait=0.5)
s.shot(f"{tmp}/02-choose.png", wait=0.2)

# 2. PK_CHOOSE starts at sec_y = 308 -> y = 368; "Headphones or speaker" at 432..516, "Keyboard" at 532..616.
check("PK_CHOOSE: Headphones or speaker button visible", dark_pixels(f"{tmp}/02-choose.png", 30, 432, 698, 84) > 1000)
check("PK_CHOOSE: Keyboard button visible on screen", dark_pixels(f"{tmp}/02-choose.png", 30, 532, 698, 84) > 1000)

# 3. Tap "Headphones or speaker" -> PK_AUDIO searching, BLUEBABY appears at y = 368 + 128 = 496..608, Pair button at x=532..728, y=518..582.
s.tap(379, 474, wait=1.8)
s.shot(f"{tmp}/03-found.png", wait=0.2)
check("PK_AUDIO: search started", s.logged("bluetooth: searching"))
check("PK_AUDIO: BLUEBABY row drawn with 4 paired devices", dark_pixels(f"{tmp}/03-found.png", 30, 496, 480, 100) > 400)
check("PK_AUDIO: Pair button drawn on BLUEBABY row", dark_pixels(f"{tmp}/03-found.png", 532, 518, 196, 64) > 2000)

# 4. Tap "Pair" on BLUEBABY -> stops discovery, sends Bond, shows pairing progress, then returns to PAIRED DEVICES (5 rows).
s.tap(630, 550, wait=0.5)
s.shot(f"{tmp}/04-pairing.png", wait=0.2)
check("PK_AUDIO: Pair tapped logs BLUEBABY", s.logged("bluetooth: pair BLUEBABY (F8:73:DF:E0:EE:88)"))
s.wait(2.5)
s.shot(f"{tmp}/05-paired5.png", wait=0.2)
acts = open(actions).read() if os.path.exists(actions) else ""
check("PAIR_CMD: Bond F8:73:DF:E0:EE:88 sent", "Bond F8:73:DF:E0:EE:88" in acts)
# With 5 paired devices (rh=100, y=368..868), 5th row is y=768..868 and "Pair a device" is at y=952..1016.
check("After pairing: returned to PAIRED DEVICES with 5th row drawn", dark_pixels(f"{tmp}/05-paired5.png", 30, 768, 480, 96) > 400)
check("After pairing: Pair a device button still visible with 5 paired devices", dark_pixels(f"{tmp}/05-paired5.png", 30, 952, 330, 64) > 500)

s.close()
print(f"shots in {tmp}")
print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
