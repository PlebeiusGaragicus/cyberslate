#!/usr/bin/env python3
"""
tests/landscape-os-test.py — End-to-end verification of the Kobo Libra Colour 1024x758 landscape OS:
  1. 1680x1264@300 landscape boot (rotate 0), centered 5x3 Home grid (Page 1 core apps, Page 2 Vibe + vibe-coded apps)
  2. Full-width top-edge Control Center pill & drawer
  3. Top-bar Genie (✦) per-app settings button across Audio, Books, Journal, Calendar, Assistant, and Vibe apps
  4. Unified Audio app (Podcasts + Files + Clips) & stateless Left=Pause / Right=Play transport dock
  5. Blank Slate & Journal Voice note stateless Left=Continuous toggle / Right=Send + hot-mic frontlight tally flash
  6. OS accelerometer API (`app.accel()` via `CYBERSLATE_ACCEL`) & demo Bubble Level app (`level`) + `cyberslate-powerd` `light pulse`
"""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_llm
from drive import ROOT, Slate, cs_dir

_bdir = os.environ.get("BUILD_DIR") or f"{ROOT}/.build/cyberslate"
host = sys.argv[1] if len(sys.argv) > 1 else os.path.join(_bdir, "cyberslate-host")
powerd_bin = os.path.join(os.path.dirname(os.path.abspath(host)), "cyberslate-powerd-host")
ok = []


def check(name, cond, why=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond or not why else f"   [{why}]"))


def wait_for(fn, secs=8.0):
    t0 = time.time()
    while time.time() - t0 < secs:
        if fn():
            return True
        time.sleep(0.15)
    return bool(fn())


def press_btn(s, which, hold_s=0.06, wait=0.50):
    s._line(f"pagebtn {which} 1 0 0")
    time.sleep(hold_s)
    s._line(f"pagebtn {which} 0 0 0")
    time.sleep(wait)


def powerd_cmd(sock_path, line):
    sk = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sk.settimeout(2.0)
    sk.connect(sock_path)
    sk.sendall((line + "\n").encode())
    out = b""
    while not out.endswith(b"\n"):
        ch = sk.recv(1024)
        if not ch:
            break
        out += ch
    sk.close()
    return out.decode().strip()


# 1. Home launcher (5x3 centered grid, Page 1 + Page 2 Vibe), Control Center, Genie, Audio, Books, Settings
s = Slate("apps", host=host, world=True)
try:
    check("1. Landscape 1680x1264@300 rotate 0 initialized",
          wait_for(lambda: s.logged("1680x1264") and s.logged("rotate 0")), s.logtext()[-300:])

    # Hold Left physical button (~0.55s) -> opens unified Control Center
    press_btn(s, 0, hold_s=0.58, wait=0.5)
    check("2. Hold Left physical button opens full-width Control Center",
          wait_for(lambda: s.logged("open status")), s.logtext()[-300:])
    s.tap(512, 500, 0.5)

    # Page 1, row 0, col 3: Audio tile (x=680, y=185)
    s.tap(680, 185, 0.9)
    check("3. Home Audio tile opens unified Audio app",
          wait_for(lambda: s.logged("open audio")), s.logtext()[-300:])

    # Tap Genie button in top bar (just left of Control Center pill: x=800, y=44)
    s.tap(800, 44, 0.7)
    check("4. Top-bar Genie (✦) button opens Audio settings",
          wait_for(lambda: s.logged("open app_info")), s.logtext()[-300:])
    # Tapping a switch row's label (x=200) must NOT toggle; only touching the switch_pill (x=930) toggles
    def smart_off():
        for fn in ("audiobooks.conf", "podcasts.conf"):
            p = os.path.join(s.home, "config", fn)
            if os.path.isfile(p) and "smart_speed=0" in open(p).read():
                return True
        return False
    s.tap(200, 563, 0.4)   # Smart Speed row label (left side) -> must NOT write smart_speed=0
    label_untouched = not smart_off()
    s.tap(930, 563, 0.5)   # Smart Speed switch_pill (right side) -> toggles OFF
    check("4b. Settings switch only toggles when touching the toggle pill itself, never the row label",
          label_untouched and wait_for(smart_off),
          f"label_untouched={label_untouched}")
    s.tap(44, 44, 0.5)   # Back to Audio
    s.tap(44, 44, 0.5)   # Close Audio to Home

    # Page 1, row 0, col 4: Books tile (x=848, y=185)
    s.tap(848, 185, 0.8)
    check("5. Home Books tile opens 5x2 landscape shelf",
          wait_for(lambda: s.logged("open books")), s.logtext()[-300:])
    s.tap(130, 220, 1.0)
    check("6. Tapping first cover opens Reader",
          wait_for(lambda: s.logged("open reader")), s.logtext()[-300:])
    s.tap(512, 380, 0.5)
    s.tap(44, 44, 0.6)
    s.tap(44, 44, 0.5)   # Back to Home

    # Page 1, row 2, col 4: Settings tile at bottom-right of full 5x3 first-party Page 1 (x=848, y=538)
    s.tap(848, 538, 0.7)
    check("7. Home Settings tile opens Split-View Settings Hub",
          wait_for(lambda: s.logged("open utilities")), s.logtext()[-300:])
    s.tap(44, 44, 0.5)   # Back to Home

    # Swipe left to Page 2 (Vibe app + vibe-coded apps)
    press_btn(s, 1, hold_s=0.06, wait=0.6)
    check("8. Home Page 2 restored (Vibe app + vibe-coded apps)",
          wait_for(lambda: s.logged("apps: page 2 of 2")), s.logtext()[-300:])
    # Page 2, row 0, col 0: Vibe app (x=176, y=185)
    s.tap(176, 185, 1.2)
    check("9. Vibe app opens from Page 2 slot 0",
          wait_for(lambda: s.logged("open vibecoder")) and not s.logged("CRASH"), s.logtext()[-300:])
finally:
    s.close()

# 2. Blank Slate opens cleanly in landscape 1024x758
srv = fake_llm.start()
a_env, b_env = srv.env_lines()
s2 = Slate("blankslate", host=host, world=True)
try:
    os.makedirs(s2.env["CYBERSLATE_SECRETS"], exist_ok=True)
    open(os.path.join(s2.env["CYBERSLATE_SECRETS"], "llm.env"), "w").write(a_env)
    open(os.path.join(s2.env["CYBERSLATE_SECRETS"], "claude.env"), "w").write(b_env)
    check("10. Blank Slate opens cleanly without crash",
          wait_for(lambda: s2.logged("open blankslate")) and not s2.logged("CRASH"), s2.logtext()[-300:])
finally:
    s2.close()

# 3. Journal Voice note: Left button toggles Continuous ON/OFF AND blinks front bezel LED (never screen frontlight)
s3 = Slate("journal:voice:paused", host=host, world=True)
try:
    check("11. Journal Voice note opens steady (bezel LED off while paused)",
          wait_for(lambda: s3.logged("open journal")) and not s3.logged("the microphone is hot"), s3.logtext()[-300:])
    vconf = os.path.join(s3.home, "journal", "voice-dock.conf")
    press_btn(s3, 0, hold_s=0.08, wait=0.6)
    check("12. Left button toggles Continuous ON and blinks front bezel LED",
          wait_for(lambda: os.path.isfile(vconf) and "continuous=1" in open(vconf).read() and s3.logged("led: the microphone is hot: blinking")),
          s3.logtext()[-400:])
    press_btn(s3, 0, hold_s=0.08, wait=0.6)
    check("13. Left button toggles Continuous OFF and turns off front bezel LED",
          wait_for(lambda: os.path.isfile(vconf) and "continuous=0" in open(vconf).read() and s3.logtext().rfind("led: off") > s3.logtext().rfind("led: the microphone is hot: blinking") > 0),
          s3.logtext()[-400:])
finally:
    s3.close()

# 4. Bubble Level app (`level`) + OS accelerometer (`CYBERSLATE_ACCEL`) + Genie (✦) button on Vibe app
s4 = Slate("level", host=host, world=True, env={"CYBERSLATE_ACCEL": "0.08,-0.05,-0.99"})
try:
    check("14. Bubble Level opens with live KX122 accelerometer data",
          wait_for(lambda: s4.logged("open level")) and not s4.logged("CRASH"), s4.logtext()[-300:])
    tare_f = os.path.join(s4.home, "level", "tare.json")
    press_btn(s4, 0, hold_s=0.08, wait=0.6)
    check("15. Left button zeroes/tares Bubble Level calibration",
          wait_for(lambda: os.path.isfile(tare_f) and abs(json.load(open(tare_f)).get("x", 0) - 0.08) < 0.01),
          open(tare_f).read() if os.path.isfile(tare_f) else "missing")
    # Tap Genie (✦) button in top bar -> opens Vibe app settings (with Change / Archive)
    s4.tap(800, 44, 0.7)
    check("16. Top-bar Genie (✦) opens settings/Change page on Vibe app",
          wait_for(lambda: s4.logged("open app_info")), s4.logtext()[-300:])
finally:
    s4.close()

# 5. cyberslate-powerd-host blinks front bezel LED (`led blink` / `light pulse`) without flashing screen frontlight
ptmp = tempfile.mkdtemp(prefix="pulse-test-")
try:
    fl_sys = os.path.join(ptmp, "brightness")
    fl_max = os.path.join(ptmp, "max_brightness")
    led_dir = os.path.join(ptmp, "led")
    os.makedirs(led_dir, exist_ok=True)
    open(os.path.join(led_dir, "max_brightness"), "w").write("255\n")
    open(os.path.join(led_dir, "brightness"), "w").write("0\n")
    open(os.path.join(led_dir, "trigger"), "w").write("none\n")
    open(os.path.join(led_dir, "delay_on"), "w").write("500\n")
    open(os.path.join(led_dir, "delay_off"), "w").write("500\n")
    lconf = os.path.join(ptmp, "light.conf")
    sock = os.path.join(ptmp, "powerd.sock")
    open(fl_max, "w").write("2047\n")
    open(fl_sys, "w").write("0\n")
    pd = subprocess.Popen(
        [powerd_bin],
        env=dict(
            os.environ,
            CYBERSLATE_POWERD_SOCK=sock,
            CYBERSLATE_POWERD_FL_SYSFS=fl_sys,
            CYBERSLATE_POWERD_LED_DIR=led_dir,
            CYBERSLATE_POWERD_LIGHT_CONF=lconf,
            CYBERSLATE_POWERD_NO_NETLINK="1",
            CYBERSLATE_POWERD_FADE_MS="0",   # (the light at once: its level is read right after it is set)
        ),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    try:
        wait_for(lambda: os.path.exists(sock), 3.0)
        powerd_cmd(sock, "light set 12")
        fl_steady = int(open(fl_sys).read().strip())
        conf_before = open(lconf).read()
        powerd_cmd(sock, "led blink")
        trig_on = open(os.path.join(led_dir, "trigger")).read().strip()
        don = open(os.path.join(led_dir, "delay_on")).read().strip()
        fl_during = int(open(fl_sys).read().strip())
        powerd_cmd(sock, "led off")
        trig_off = open(os.path.join(led_dir, "trigger")).read().strip()
        led_b_off = open(os.path.join(led_dir, "brightness")).read().strip()
        conf_after = open(lconf).read()
        check("17. powerd `led blink` blinks front bezel LED (`trigger=timer`) and keeps screen frontlight completely steady",
              trig_on == "timer" and don == "350" and fl_during == fl_steady
              and trig_off == "none" and led_b_off == "0" and conf_before == conf_after,
              f"trig_on={trig_on} don={don} fl={fl_steady}->{fl_during} trig_off={trig_off} b_off={led_b_off}")
    finally:
        pd.terminate()
        pd.wait(3)
finally:
    import shutil
    shutil.rmtree(ptmp, ignore_errors=True)

if all(ok):
    print(f"landscape-os-test: ok ({len(ok)}/{len(ok)})")
    sys.exit(0)
print(f"landscape-os-test: FAILED ({sum(ok)}/{len(ok)})")
sys.exit(1)
