#!/usr/bin/env python3
"""
tests/os-layer-test.py — end-to-end host tests for the OS layer's services:
  1. In-shell single-owner screensaver (`subscribe shell` -> `sleep_prepare` -> `shell_render_sleepscreen`
     -> `run_path("last-sleep.png")` -> `sleep_ready` -> `powerd` cuts light & enters `screenSaver`).
  2. `mode=none` live-framebuffer capture (`sleep_grab_fb` -> `SLEEP_UNDER` + blurred `last-sleep.png`).
  3. `readyToSuspend` -> Shell programs `rtc +N` on `cyberslate-powerd` when scheduled updates are enabled,
     and skips `rtc` when `update=off`.
  4. `event rtc_wake` -> Shell acquires `hold sleep-sync`, spawns background `sleep-sync`, re-renders the
     sleep screen while still asleep, and releases `unhold sleep-sync`.
  5. Wake cancelling `sleep_prepare` broadcasts `event wake` so Shell releases refresh holds cleanly.

Usage: python3 -I tests/os-layer-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, socket, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
import drive
from mock_daemons import MockDaemons

HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
POWERD = os.path.join(os.path.dirname(os.path.abspath(HOST)), "cyberslate-powerd-host")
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
        return open(path, errors="replace").read()
    except OSError:
        return ""


def pd_cmd(sock_path, line):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(3.0)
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


def wait_for(pred, secs=6.0):
    end = time.monotonic() + secs
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(0.05)
    return bool(pred())


tmp = tempfile.mkdtemp(prefix="os-layer-")
try:
    sock_path = os.path.join(tmp, "powerd.sock")
    key_fifo = os.path.join(tmp, "pwrkey.ev")
    uev_fifo = os.path.join(tmp, "uev.pipe")
    touch_fifo = os.path.join(tmp, "touch.ev")
    os.mkfifo(key_fifo)
    os.mkfifo(uev_fifo)
    os.mkfifo(touch_fifo)

    fl_file = os.path.join(tmp, "fl_brightness")
    bat_dir = os.path.join(tmp, "bat")
    ac_file = os.path.join(tmp, "ac_online")
    hall_file = os.path.join(tmp, "hall_detect")
    rtc_dir = os.path.join(tmp, "rtc0")
    state_file = os.path.join(tmp, "power_state")
    cover_conf = os.path.join(tmp, "cover.conf")
    pd_log = os.path.join(tmp, "powerd.log")

    wfile(fl_file, "50\n")
    wfile(os.path.join(tmp, "fl_max"), "100\n")
    wfile(os.path.join(bat_dir, "capacity"), "80\n")
    wfile(os.path.join(bat_dir, "voltage_now"), "3950000\n")
    wfile(os.path.join(bat_dir, "current_now"), "-30000\n")
    wfile(os.path.join(bat_dir, "status"), "Discharging\n")
    wfile(ac_file, "0\n")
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
        CYBERSLATE_POWERD_BAT_DIR=bat_dir,
        CYBERSLATE_POWERD_AC_ONLINE=ac_file,
        CYBERSLATE_POWERD_HALL_FILE=hall_file,
        CYBERSLATE_POWERD_RTC_DIR=rtc_dir,
        CYBERSLATE_POWERD_POWER_STATE=state_file,
        CYBERSLATE_POWERD_COVER_CONF=cover_conf,
        CYBERSLATE_POWERD_LOG=pd_log,
        CYBERSLATE_POWERD_NO_NETLINK="1",
        CYBERSLATE_POWERD_SUSPEND_DELAY_MS="900",
        CYBERSLATE_POWERD_RTS_GRACE_MS="800",
        CYBERSLATE_POWERD_SLEEP_PREP_MS="4000",
        CYBERSLATE_POWERD_STAY_SS_ON_RESUME="1",
        CYBERSLATE_POWERD_BATT_WATCH_S="0",
        CYBERSLATE_POWERD_FADE_MS="0",   # (the light at once: its level is read right after each event)
    )
    # Keep write ends of powerd FIFOs open so powerd never sees EOF
    p_key_w = os.open(key_fifo, os.O_RDWR | os.O_NONBLOCK)
    p_uev_w = os.open(uev_fifo, os.O_RDWR | os.O_NONBLOCK)
    p_touch_w = os.open(touch_fifo, os.O_RDWR | os.O_NONBLOCK)
    pd_log_f = open(pd_log, "w")
    powerd_proc = subprocess.Popen([POWERD], env=penv, stdout=subprocess.DEVNULL, stderr=pd_log_f)

    try:
        wait_for(lambda: os.path.exists(sock_path), 4.0)

        # ---- Test 1 & 2 & 3: In-shell screensaver (mode=none, then mode=today + rtc +N) ----
        home = os.path.join(tmp, "home")
        run_dir = os.path.join(tmp, "run")
        os.makedirs(run_dir, exist_ok=True)
        shutil.copytree(os.path.join(ROOT, "tools/shots-seed"), home)
        os.makedirs(os.path.join(home, "logs"), exist_ok=True)
        wfile(os.path.join(home, "config/startup.conf"), "lock=none\n")
        wfile(os.path.join(home, "config/screensaver.conf"), "mode=none\nupdate=off\n")
        # Pre-seed pyapp caps so `sleep-sync` in Test 4 doesn't cold-boot 15+ Python apps to probe bg=0
        cs_dir_p = drive.cs_dir(ROOT)
        for sub in ("pyapps", "vibe"):
            sd = os.path.join(cs_dir_p, sub)
            if os.path.isdir(sd):
                for app_id in os.listdir(sd):
                    if app_id.startswith("."):
                        continue
                    caps = "face=1\nsync=0\nbg=0\n" if app_id == "calendar" else "face=0\nsync=0\nbg=0\n"
                    wfile(os.path.join(home, "pyapps", f"{app_id}.caps"), caps)
        cs_log = os.path.join(home, "logs/cyberslate.txt")

        with MockDaemons(os.path.join(tmp, "md"), wifi_radio=1, wifi_state="CONNECTED",
                         wifi_profiles=[{"netid": 0, "ssid": "TestNet", "secured": 1}]) as md:
            senv = dict(
                os.environ,
                CYBERSLATE_HOME=home,
                CYBERSLATE_DIR=drive.cs_dir(ROOT),
                CYBERSLATE_SECRETS=os.path.join(tmp, "sec"),
                CYBERSLATE_RUN_DIR=run_dir,
                CYBERSLATE_STORAGE_TEST="1",
                CYBERSLATE_LOG=cs_log,
                CYBERSLATE_SCREEN="1072x1448@300",
                CYBERSLATE_EVDEV="1",
                CYBERSLATE_TOUCH=touch_fifo,
                CYBERSLATE_POWERD_SOCK=sock_path,
                CYBERSLATE_NETD_SOCK=md.netd_sock,
                CYBERSLATE_BTD_SOCK=md.btd_sock,
                CYBERSLATE_SLEEP_TEST_WAKE="180",
            )
            shell_proc = subprocess.Popen([HOST, "apps"], env=senv, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                check("shell starts and tells powerd what stays a standby",
                      wait_for(lambda: "loaded " in rfile(cs_log) and "standby: stayed by" in rfile(cs_log), 6.0),
                      rfile(cs_log)[-300:])
                time.sleep(0.3)

                # 1. Trigger sleep with mode=none: Shell grabs live fb -> renders blurred sleep frame -> saves last-sleep.png -> sleep_ready
                pd_cmd(sock_path, "sleep")
                check("1. mode=none renders in-shell on sleep_prepare",
                      wait_for(lambda: "sleepscreen: none drawn (sleep_prepare" in rfile(cs_log), 5.0),
                      rfile(cs_log)[-300:])
                check("1. mode=none writes SLEEP_UNDER and last-sleep.png",
                      os.path.exists(os.path.join(run_dir, "sleep-under")) and
                      os.path.getsize(os.path.join(run_dir, "last-sleep.png")) > 500)
                check("1. powerd transitions to screenSaver and cuts frontlight after sleep_ready",
                      wait_for(lambda: "state=screenSaver" in pd_cmd(sock_path, "status") or
                                       "state=readyToSuspend" in pd_cmd(sock_path, "status"), 4.0) and
                      rfile(fl_file).strip() == "0",
                      f"st={pd_cmd(sock_path, 'status')} fl={rfile(fl_file).strip()}")

                # Wait past readyToSuspend (update=off -> no rtc armed)
                time.sleep(1.3)
                check("1. update=off does not arm rtc",
                      "sleep: wake in " not in rfile(cs_log), rfile(cs_log)[-200:])

                # Wake back up
                pd_cmd(sock_path, "wake")
                check("2. wake returns shell to active and restores frontlight",
                      wait_for(lambda: "power 0: awake" in rfile(cs_log) and rfile(fl_file).strip() != "0", 4.0),
                      f"fl={rfile(fl_file).strip()} log={rfile(cs_log)[-200:]}")

                # 2. Switch to mode=today + update=4 -> sleep_prepare draws Today + readyToSuspend arms rtc +180
                wfile(os.path.join(home, "config/screensaver.conf"), "mode=today\nupdate=4\n")
                os.unlink(os.path.join(run_dir, "last-sleep.png"))
                pd_cmd(sock_path, "sleep")
                check("3. mode=today renders in-shell on sleep_prepare",
                      wait_for(lambda: "sleepscreen: today drawn (sleep_prepare" in rfile(cs_log), 6.0),
                      rfile(cs_log)[-300:])
                check("3. mode=today saves last-sleep.png",
                      os.path.exists(os.path.join(run_dir, "last-sleep.png")) and
                      os.path.getsize(os.path.join(run_dir, "last-sleep.png")) > 500)
                check("3. readyToSuspend programs rtc +180 on powerd",
                      wait_for(lambda: "sleep: wake in 180 s (cyberslate-powerd rtc)" in rfile(cs_log), 5.0),
                      rfile(cs_log)[-300:])
                check("3. powerd armed wakealarm in rtc0",
                      wait_for(lambda: int(rfile(os.path.join(rtc_dir, "wakealarm")).strip() or "0") > 0, 4.0),
                      f"wakealarm={rfile(os.path.join(rtc_dir, 'wakealarm')).strip()}")

                # 4. Simulate RTC wake deterministically using a FIFO power_state (just like real kernel suspend!)
                pd_cmd(sock_path, "wake")
                wait_for(lambda: rfile(cs_log).count("power 0: awake") >= 2, 4.0)
                if os.path.exists(state_file):
                    os.unlink(state_file)
                os.mkfifo(state_file)
                wfile(os.path.join(home, "config/screensaver.conf"), "mode=today\nupdate=off\n")
                pd_cmd(sock_path, "sleep")
                wait_for(lambda: rfile(cs_log).count("sleepscreen: today drawn (sleep_prepare") >= 2, 6.0)
                pd_cmd(sock_path, "rtc +3")
                # Wait until powerd arms wakealarm and blocks writing "mem\n" to the FIFO, then wait past alarm and resume
                wait_for(lambda: "entering suspend" in rfile(pd_log).split("powerd: wake")[-1], 5.0)
                time.sleep(3.2)
                with open(state_file, "r") as sf:
                    sf.read(16)
                os.unlink(state_file)
                check("4. rtc_wake runs background sleep-sync and re-renders Today in-shell",
                      wait_for(lambda: "sleep: rtc_wake: the sleep face's fetch" in rfile(cs_log) and
                                       "sleepscreen: today drawn (rtc_wake" in rfile(cs_log), 12.0),
                      f"cs_log={rfile(cs_log)[-400:]}\npd_log={rfile(pd_log)[-300:]}")
                check("4. sleep-sync releases hold sleep-sync when done",
                      wait_for(lambda: "sleep: the sleep face's fetch finished" in rfile(cs_log) and
                                       "sleep-sync" not in pd_cmd(sock_path, "holds"), 4.0),
                      f"holds={pd_cmd(sock_path, 'holds')} log={rfile(cs_log)[-200:]}")

                # 5. Wake cancelling sleep_prepare broadcasts wake (never leaves shell stuck)
                pd_cmd(sock_path, "wake")
                wait_for(lambda: "state=active" in pd_cmd(sock_path, "status"), 4.0)
                s_sub = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s_sub.settimeout(2.0)
                s_sub.connect(sock_path)
                s_sub.sendall(b"subscribe\n")
                s_sub.recv(256)
                # Ask powerd to sleep with a separate client; immediately wake before prep completes
                wfile(os.path.join(home, "config/screensaver.conf"), "mode=none\nupdate=off\n")
                pd_cmd(sock_path, "hold cancel-test")
                pd_cmd(sock_path, "sleep")
                pd_cmd(sock_path, "wake")
                pd_cmd(sock_path, "unhold cancel-test")
                time.sleep(0.3)
                s_sub.setblocking(False)
                ev_txt = ""
                try:
                    ev_txt = s_sub.recv(4096).decode(errors="replace")
                except OSError:
                    pass
                s_sub.close()
                check("5. wake during/after sleep_prepare always broadcasts event wake",
                      "event wake" in ev_txt and "state=active" in pd_cmd(sock_path, "status"),
                      f"ev={ev_txt!r} st={pd_cmd(sock_path, 'status')}")
            finally:
                shell_proc.terminate()
                try:
                    shell_proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    shell_proc.kill()
    finally:
        powerd_proc.terminate()
        try:
            powerd_proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            powerd_proc.kill()
        pd_log_f.close()
        for fd in (p_key_w, p_uev_w, p_touch_w):
            try:
                os.close(fd)
            except OSError:
                pass
finally:
    shutil.rmtree(tmp, ignore_errors=True)

print(f"{sum(ok)}/{len(ok)} checks passed")
sys.exit(0 if all(ok) else 1)
