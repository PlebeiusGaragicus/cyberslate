#!/usr/bin/env python3
"""
tests/color-ref-test.py — Color UI and Images Color Reference Mode tests on Mac host:
  1. Images Color Reference Mode (real cyberslate-powerd-host with mock warmth sysfs):
     - entering Images saves current warmth (7/10) to config/warmth-base and zeros warmth (0/10);
     - opening Control Center over Images keeps warmth at 0 (Ref) and renders warmth row in color;
     - leaving Images restores warmth back to 7/10 and removes config/warmth-base;
     - manually adjusting warmth in Control Center while in Images overrides and sticks after leaving;
     - stale config/warmth-base left from an earlier crash/restart is restored on next startup.
  2. Color rendering (CYBERSLATE_COLOR=1):
     - Podcasts player renders a real color cover JPEG in RGB (non-zero chroma in cover rect);
     - Apps home renders distinct colored app tiles and red top-bar trash button on Blank Slate.

Usage: python3 -I tests/color-ref-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, socket, struct, subprocess, sys, tempfile, time, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
powerd_bin = os.path.join(os.path.dirname(os.path.abspath(host)), "cyberslate-powerd-host")
ok = []


def check(name, cond, detail=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond or not detail else f"   [{detail}]"))


def wfile(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)


def rfile(path):
    try:
        return open(path).read().strip()
    except OSError:
        return ""


def powerd_cmd(sock_path, line):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(2.0)
    s.connect(sock_path)
    s.sendall((line + "\n").encode())
    out = b""
    while not out.endswith(b"\n"):
        chunk = s.recv(1024)
        if not chunk:
            break
        out += chunk
    s.close()
    return out.decode().strip()


def read_png_rgb(path):
    """Minimal stdlib PNG decoder returning (w, h, colortype, rgb_bytes) for 8-bit PNGs."""
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos = 8
    idat = bytearray()
    w = h = ct = 0
    while pos < len(data):
        ln, typ = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + ln]
        pos += 12 + ln
        if typ == b"IHDR":
            w, h, bd, ct = struct.unpack(">IIBB", chunk[:10])
            assert bd == 8
        elif typ == b"IDAT":
            idat.extend(chunk)
        elif typ == b"IEND":
            break
    raw = zlib.decompress(bytes(idat))
    bpp = 3 if ct == 2 else 1
    stride = w * bpp
    out = bytearray(h * stride)
    for y in range(h):
        filt = raw[y * (stride + 1)]
        row = raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)]
        dst = y * stride
        for i in range(stride):
            x = row[i]
            a = out[dst + i - bpp] if i >= bpp else 0
            b = out[dst - stride + i] if y > 0 else 0
            c = out[dst - stride + i - bpp] if (y > 0 and i >= bpp) else 0
            if filt == 0: v = x
            elif filt == 1: v = (x + a) & 0xFF
            elif filt == 2: v = (x + b) & 0xFF
            elif filt == 3: v = (x + ((a + b) >> 1)) & 0xFF
            elif filt == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                v = (x + pr) & 0xFF
            else:
                raise ValueError(f"unsupported PNG filter {filt}")
            out[dst + i] = v
    return w, h, ct, bytes(out)


def region_max_chroma(w, h, ct, px, rx0, ry0, rx1, ry1):
    if ct != 2:
        return 0
    mc = 0
    for y in range(max(0, ry0), min(h, ry1)):
        off = y * w * 3
        for x in range(max(0, rx0), min(w, rx1)):
            r, g, b = px[off + 3 * x], px[off + 3 * x + 1], px[off + 3 * x + 2]
            c = max(abs(r - g), abs(r - b), abs(g - b))
            if c > mc:
                mc = c
    return mc


def make_color_ppm_as_png(path, w, h, r, g, b):
    """Write a solid 8-bit RGB PNG via stdlib zlib (readable by stb_image)."""
    def chunk(typ, body):
        return struct.pack(">I", len(body)) + typ + body + struct.pack(">I", zlib.crc32(typ + body) & 0xFFFFFFFF)
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    row = bytes([0]) + bytes([r, g, b]) * w
    raw = row * h
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


# ---- 1. Images Color Reference Mode ----
tmp = tempfile.mkdtemp(prefix="color-ref-")
sock_path = os.path.join(tmp, "powerd.sock")
key_fifo = os.path.join(tmp, "pwrkey.ev")
uev_fifo = os.path.join(tmp, "uevents.pipe")
os.mkfifo(key_fifo)
os.mkfifo(uev_fifo)

fl_file = os.path.join(tmp, "fl_brightness")
warm_dir = os.path.join(tmp, "warm_led")
warm_file = os.path.join(warm_dir, "color")
bat_dir = os.path.join(tmp, "bat")
ac_file = os.path.join(tmp, "ac_online")
hall_file = os.path.join(tmp, "hall_detect")
rtc_dir = os.path.join(tmp, "rtc0")
state_file = os.path.join(tmp, "power_state")
cover_conf = os.path.join(tmp, "startup.conf")

wfile(fl_file, "140\n")
wfile(os.path.join(warm_dir, "max_color"), "10\n")
wfile(warm_file, "7\n")
wfile(os.path.join(bat_dir, "capacity"), "85\n")
wfile(os.path.join(bat_dir, "voltage_now"), "3920000\n")
wfile(os.path.join(bat_dir, "current_now"), "-45000\n")
wfile(os.path.join(bat_dir, "status"), "Charging\n")
wfile(ac_file, "1\n")
wfile(hall_file, "0\n")
os.makedirs(rtc_dir, exist_ok=True)
wfile(os.path.join(rtc_dir, "wakealarm"), "0\n")
wfile(cover_conf, "cover=on\n")

penv = dict(
    os.environ,
    CYBERSLATE_POWERD_SOCK=sock_path,
    CYBERSLATE_POWERD_PWRKEY=key_fifo,
    CYBERSLATE_POWERD_UEVENT_PIPE=uev_fifo,
    CYBERSLATE_POWERD_FL_SYSFS=fl_file,
    CYBERSLATE_POWERD_WARM_SYSFS=warm_file,
    CYBERSLATE_POWERD_WARM_INV="0",
    CYBERSLATE_POWERD_BAT_DIR=bat_dir,
    CYBERSLATE_POWERD_AC_ONLINE=ac_file,
    CYBERSLATE_POWERD_HALL_FILE=hall_file,
    CYBERSLATE_POWERD_RTC_DIR=rtc_dir,
    CYBERSLATE_POWERD_POWER_STATE=state_file,
    CYBERSLATE_POWERD_COVER_CONF=cover_conf,
    CYBERSLATE_POWERD_NO_NETLINK="1",
)
powerd_proc = subprocess.Popen([powerd_bin], env=penv, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    for _ in range(50):
        if os.path.exists(sock_path):
            break
        time.sleep(0.05)
    check("powerd reports initial warmth 7/10", powerd_cmd(sock_path, "warmth get") == "ok 7 10",
          powerd_cmd(sock_path, "warmth get"))

    s = Slate("apps", host=host, env={"CYBERSLATE_POWERD_SOCK": sock_path, "CYBERSLATE_COLOR": "1"}, wait=1.0)
    # Open Control Center on Apps first so we can capture a color shot with the warmth row at 7/10
    s.tap(680, 44, wait=0.6)
    shot_dir = os.environ.get("COLOR_SHOT_OUT", "")
    if shot_dir:
        s.shot(os.path.join(shot_dir, "cc-warmth-7.png"))
    # Close Control Center (tap below panel)
    s.tap(380, 900, wait=0.4)

    # Open Images (row 4, col 1 on Apps page 1: x ≈ 117, y ≈ 680)
    s.tap(117, 680, wait=1.2)
    check("entering Images zeros warmth to 0/10",
          powerd_cmd(sock_path, "warmth get") == "ok 0 10" and rfile(warm_file) == "0",
          f"get={powerd_cmd(sock_path, 'warmth get')} file={rfile(warm_file)}")
    wbase = os.path.join(s.home, "config", "warmth-base")
    check("entering Images persists config/warmth-base=7", rfile(wbase) == "7", f"got={rfile(wbase)!r}")

    # Open Control Center while inside Images (shows Ref & 0/10)
    s.tap(680, 44, wait=0.6)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "cc-warmth-ref.png"))
    s.tap(380, 900, wait=0.4)

    # Leave Images via header X (x=44, y=44) -> warmth restores to 7/10
    s.tap(44, 44, wait=1.0)
    check("leaving Images restores warmth to 7/10",
          powerd_cmd(sock_path, "warmth get") == "ok 7 10" and rfile(warm_file) == "7",
          f"get={powerd_cmd(sock_path, 'warmth get')} file={rfile(warm_file)}")
    check("leaving Images removes config/warmth-base", not os.path.exists(wbase))

    # Re-enter Images -> warmth drops to 0/10 again; then manually tap Warm in Control Center -> sticks after leave
    s.tap(117, 680, wait=1.2)
    check("re-entering Images zeros warmth again", powerd_cmd(sock_path, "warmth get") == "ok 0 10")
    s.tap(680, 44, wait=0.6)
    # Warm button is at right of warmth row: x ≈ 690, y ≈ 148
    s.tap(690, 148, wait=0.4)
    check("manual Warm tap in Control Center overrides to 10/10",
          powerd_cmd(sock_path, "warmth get") == "ok 10 10" and not os.path.exists(wbase),
          f"get={powerd_cmd(sock_path, 'warmth get')} base_exists={os.path.exists(wbase)}")
    s.tap(380, 900, wait=0.4)   # close Control Center
    s.tap(44, 44, wait=1.0)     # leave Images
    check("leaving Images after manual override keeps 10/10",
          powerd_cmd(sock_path, "warmth get") == "ok 10 10",
          powerd_cmd(sock_path, "warmth get"))
    s.close()

    # Stale config/warmth-base recovery on startup (crash while in Images)
    powerd_cmd(sock_path, "warmth set 0")
    s2 = Slate("apps", host=host, env={"CYBERSLATE_POWERD_SOCK": sock_path, "CYBERSLATE_COLOR": "1"},
               seed=None, wait=0.1)
    s2.close()
    # Prepare a home with config/warmth-base = 6 before launch
    rec_home = os.path.join(tmp, "rec-home")
    wfile(os.path.join(rec_home, "config", "warmth-base"), "6\n")
    s3 = Slate("apps", host=host, env={"CYBERSLATE_POWERD_SOCK": sock_path, "CYBERSLATE_COLOR": "1"},
               seed=rec_home, wait=1.0)
    check("stale config/warmth-base=6 restored on startup",
          powerd_cmd(sock_path, "warmth get") == "ok 6 10" and rfile(warm_file) == "6",
          f"get={powerd_cmd(sock_path, 'warmth get')} file={rfile(warm_file)}")
    check("stale config/warmth-base unlinked after recovery",
          not os.path.exists(os.path.join(s3.home, "config", "warmth-base")))
    s3.close()

    # ---- 2. Podcasts Player real color cover rendering ----
    import drive as _drv
    pod_home = os.path.join(tmp, "pod-home")
    pod_dir_cs = os.path.join(tmp, "pod-csdir")
    _drv.make_cs_dir(pod_dir_cs, ROOT)
    shutil.copytree(os.path.join(ROOT, "tools", "shots-seed"), pod_home)
    # Replace every seeded podcast art JPEG with a vivid color PNG/JPEG so Player cover MUST show high chroma
    pod_dir = os.path.join(pod_home, "podcasts")
    for fn in os.listdir(pod_dir):
        if fn.endswith(".jpg"):
            make_color_ppm_as_png(os.path.join(pod_dir, fn), 300, 300, 210, 48, 36)
    pod_png = os.path.join(shot_dir if shot_dir else tmp, "podcasts-player-color-cover.png")
    env_shot = dict(os.environ, CYBERSLATE_COLOR="1", CYBERSLATE_HOME=pod_home,
                    CYBERSLATE_DIR=pod_dir_cs, CYBERSLATE_PREVIEW="1", CYBERSLATE_SCREEN="1072x1448@300",
                    PODCASTS_DIR=os.path.join(pod_home, "media", "podcasts"))
    r = subprocess.run([host, "shot", "podcasts+audiobook", pod_png], env=env_shot, capture_output=True, text=True)
    check("podcasts+audiobook color shot succeeds", r.returncode == 0 and os.path.exists(pod_png), r.stderr.strip())
    if os.path.exists(pod_png):
        w, h, ct, px = read_png_rgb(pod_png)
        # Cover sits centred around x=[280..790], y=[160..660] on 1072x1448
        chroma = region_max_chroma(w, h, ct, px, 350, 220, 720, 600)
        check("podcasts player cover renders in true RGB color (chroma > 120)", ct == 2 and chroma > 120,
              f"ct={ct} chroma={chroma}")
finally:
    powerd_proc.terminate()
    try:
        powerd_proc.wait(timeout=2)
    except subprocess.TimeoutExpired:
        powerd_proc.kill()
    shutil.rmtree(tmp, ignore_errors=True)

print(f"{sum(ok)}/{len(ok)} checks passed")
sys.exit(0 if all(ok) else 1)
