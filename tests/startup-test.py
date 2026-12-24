#!/usr/bin/env python3
"""
tests/startup-test.py — Kobo CyberSlate-only boot, boot-once failsafe, heartbeat watchdog,
Settings › Start up toggle, escape hatches, and poweroff/reboot tests on the Mac (zero device dependency).

Exercises the real cyberslate-host binary and real device/kobo-startup.sh against a sandboxed mock
/etc/init.d/rcS environment; the power pop-up's Power off and Restart against the real cyberslate-powerd-host.
Usage: python3 -I tests/startup-test.py [BUILD_DIR/cyberslate-host]
"""
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive

host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
KOBO_SH = f"{root}/device/kobo-startup.sh"

ok = []
def check(name, cond, why=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else f"   ({why})"))


def write_exec(path, body):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(body)
    os.chmod(path, 0o755)


STOCK_RCS = """#!/bin/sh
echo "rcS: mount and init"
/usr/local/Kobo/hindenburg &
/usr/local/Kobo/nickel -platform kobo &
"""


def make_sandbox(td):
    sb = {
        "bin": f"{td}/bin",
        "dir": f"{td}/opt-cs",
        "home": f"{td}/home",
        "tmp": f"{td}/tmp",
        "rcs": f"{td}/rcS",
        "events": f"{td}/events.log",
    }
    for k in ("bin", "dir", "home", "tmp"):
        os.makedirs(sb[k], exist_ok=True)
    os.makedirs(f"{sb['dir']}/bin", exist_ok=True)
    shutil.copy2(KOBO_SH, f"{sb['dir']}/kobo-startup.sh")
    os.chmod(f"{sb['dir']}/kobo-startup.sh", 0o755)
    open(sb["rcs"], "w").write(STOCK_RCS)
    os.chmod(sb["rcs"], 0o755)
    open(sb["events"], "w").close()

    write_exec(f"{sb['dir']}/bin/cyberslate", f"""#!/bin/sh
echo "mock-cyberslate $*" >> "{sb['events']}"
sleep 60
""")
    write_exec(f"{sb['bin']}/mock-poweroff", f'#!/bin/sh\necho "mock-poweroff" >> "{sb["events"]}"\nexit 0\n')
    write_exec(f"{sb['bin']}/mock-reboot", f'#!/bin/sh\necho "mock-reboot" >> "{sb["events"]}"\nexit 0\n')

    env = dict(os.environ)
    env["PATH"] = f"{sb['bin']}:{env.get('PATH', '')}"
    env["CYBERSLATE_DIR"] = sb["dir"]
    env["CYBERSLATE_HOME"] = sb["home"]
    env["CYBERSLATE_KOBO_RCS"] = sb["rcs"]
    env["CYBERSLATE_STARTUP_SH"] = f"{sb['dir']}/kobo-startup.sh"
    env["CYBERSLATE_BOOT_ARMING"] = f"{sb['dir']}/boot-arming"
    env["CYBERSLATE_STARTUP_ARMED"] = f"{sb['tmp']}/startup-armed"
    env["CYBERSLATE_BOOT_FALLBACK"] = f"{sb['tmp']}/boot-fallback"
    env["CYBERSLATE_KOBO_CHOSEN"] = f"{sb['tmp']}/kobo-chosen"
    env["CYBERSLATE_KOBO_FILE"] = f"{sb['tmp']}/KOBO"
    env["CYBERSLATE_KOBO_FILE2"] = f"{sb['home']}/KOBO"
    env["CYBERSLATE_HEARTBEAT"] = f"{sb['tmp']}/heartbeat"
    env["CYBERSLATE_GUARD_PID"] = f"{sb['tmp']}/guard.pid"
    env["CYBERSLATE_POWERD_PID"] = f"{sb['tmp']}/powerd.pid"
    env["CYBERSLATE_POWERD_SOCK"] = f"{sb['tmp']}/powerd.sock"
    env["CYBERSLATE_NETD_PID"] = f"{sb['tmp']}/netd.pid"
    env["CYBERSLATE_NETD_SOCK"] = f"{sb['tmp']}/netd.sock"
    env["CYBERSLATE_BTD_PID"] = f"{sb['tmp']}/btd.pid"
    env["CYBERSLATE_BTD_SOCK"] = f"{sb['tmp']}/btd.sock"
    env["CYBERSLATE_BTD_PCM"] = f"{sb['tmp']}/a2dp.pcm"
    env["CYBERSLATE_APP_PID"] = f"{sb['tmp']}/app.pid"
    env["CYBERSLATE_DEPLOY_DIR"] = f"{sb['dir']}/.deploy"
    env["CYBERSLATE_NICKEL_FIFO"] = f"{sb['tmp']}/nickel-hardware-status"
    env["CYBERSLATE_STARTUP_LOG"] = f"{sb['home']}/logs/startup.txt"
    env["CYBERSLATE_GUARD_POLL"] = "1"
    env["CYBERSLATE_GUARD_STALL"] = "2"
    env["CYBERSLATE_GUARD_MAX_CRASH"] = "2"
    env["CYBERSLATE_MOCK_STOCK_KOBO"] = f'echo "mock-stock-kobo" >> "{sb["events"]}"'
    env["CYBERSLATE_POWEROFF_CMD"] = f"{sb['bin']}/mock-poweroff"
    env["CYBERSLATE_REBOOT_CMD"] = f"{sb['bin']}/mock-reboot"
    sb["env"] = env
    return sb


def kill_sandbox_bg(sb):
    for pf in ("guard.pid", "app.pid", "powerd.pid", "netd.pid", "btd.pid"):
        p = f"{sb['tmp']}/{pf}"
        if os.path.exists(p):
            try:
                os.kill(int(open(p).read().strip()), 15)
            except Exception:
                pass


def run_sh(sb, *args):
    return subprocess.run(["/bin/sh", f"{sb['dir']}/kobo-startup.sh", *args], env=sb["env"], capture_output=True, text=True)


def events(sb):
    return open(sb["events"]).read() if os.path.exists(sb["events"]) else ""


def wait_for(fn, timeout=6.0, step=0.1):
    end = time.time() + timeout
    while time.time() < end:
        if fn():
            return True
        time.sleep(step)
    return bool(fn())


with tempfile.TemporaryDirectory(prefix="startup-test.") as td:
    # ---- 1. Boot-once failsafe & heartbeat inside real cyberslate-host ----------------------------------------------
    arm1 = f"{td}/arm1/boot-arming"
    hb1 = f"{td}/hb1"
    os.makedirs(os.path.dirname(arm1), exist_ok=True)
    open(arm1, "w").write("armed\n")
    s = drive.Slate("apps", host=host, env={
        "CYBERSLATE_BOOT_ARMING": arm1,
        "CYBERSLATE_HEARTBEAT": hb1,
        "CYBERSLATE_HEARTBEAT_S": "1",
    }, wait=1.8)
    check("1a. first frame alone does NOT clear boot-arming", os.path.exists(arm1))
    s._line("radio 401")
    time.sleep(0.5)
    check("1b. non-user events do NOT clear boot-arming", os.path.exists(arm1))
    hb_a = open(hb1).read().strip() if os.path.exists(hb1) else ""
    wait_for(lambda: os.path.exists(hb1) and open(hb1).read().strip() != hb_a, timeout=2.5)
    hb_b = open(hb1).read().strip() if os.path.exists(hb1) else ""
    check("1c. runtime heartbeat written and advancing while awake", bool(hb_a) and bool(hb_b) and hb_a != hb_b, f"{hb_a!r} -> {hb_b!r}")
    s.tap(379, 980, wait=0.6)
    check("1d. real user touch after frame clears boot-arming",
          not os.path.exists(arm1) and s.logged("boot confirmed (frame + user input)"))
    s.close()

    arm2 = f"{td}/arm2/boot-arming"
    os.makedirs(os.path.dirname(arm2), exist_ok=True)
    open(arm2, "w").write("armed\n")
    s2 = drive.Slate("apps", host=host, env={"CYBERSLATE_BOOT_ARMING": arm2}, wait=1.5)
    check("1e. boot-arming stays armed before key/button", os.path.exists(arm2))
    s2._line("key pagedown")
    time.sleep(0.5)
    check("1f. real key event after frame clears boot-arming", not os.path.exists(arm2))
    s2.close()

    # ---- 2. kobo-startup.sh on / status / off against mock /etc/init.d/rcS -----------------------------------------
    sb = make_sandbox(f"{td}/sb-rcs")
    r_st0 = run_sh(sb, "status")
    check("2a. status starts off", r_st0.returncode != 0 and "hook=off" in r_st0.stdout)
    r_on = run_sh(sb, "on")
    rcs_now = open(sb["rcs"]).read()
    check("2b. `on` backs up rcS.stock and inserts hook before hindenburg",
          r_on.returncode == 0
          and os.path.exists(sb["rcs"] + ".stock")
          and open(sb["rcs"] + ".stock").read() == STOCK_RCS
          and "# cyberslate-kobo-hook" in rcs_now
          and rcs_now.index("# cyberslate-kobo-hook") < rcs_now.index("/usr/local/Kobo/hindenburg"))
    r_shn = subprocess.run(["/bin/sh", "-n", sb["rcs"]], capture_output=True)
    check("2c. patched rcS passes sh -n", r_shn.returncode == 0)
    r_st1 = run_sh(sb, "status")
    check("2d. status reports hook=on", r_st1.returncode == 0 and "hook=on" in r_st1.stdout)
    r_on2 = run_sh(sb, "on")
    check("2e. second `on` is idempotent", r_on2.returncode == 0 and open(sb["rcs"]).read().count("# cyberslate-kobo-hook") == 1)
    open(sb["env"]["CYBERSLATE_BOOT_ARMING"], "w").write("armed\n")
    r_off = run_sh(sb, "off")
    check("2f. `off` restores exact rcS.stock and clears boot-arming",
          r_off.returncode == 0
          and open(sb["rcs"]).read() == STOCK_RCS
          and not os.path.exists(sb["env"]["CYBERSLATE_BOOT_ARMING"]))

    # ---- 2g-j. the slate's name on the network: the serial's last four, or what the owner set; answered with SSH -----
    sb["env"]["CYBERSLATE_KOBO_VERSION"] = f"{sb['tmp']}/version"
    sb["env"]["CYBERSLATE_KMDNS_PID"] = f"{sb['tmp']}/kmdns.pid"
    open(f"{sb['tmp']}/version", "w").write("N428658028AB7,4.9.77,4.41.23145,4.9.77,4.9.77,00000000-0000-0000-0000-000000000390\n")
    os.makedirs(f"{sb['home']}/config", exist_ok=True)
    r_nm = run_sh(sb, "name")
    kept = open(f"{sb['home']}/config/ssh-name").read().strip() if os.path.exists(f"{sb['home']}/config/ssh-name") else ""
    check("2g. the slate's name is cyberslate- and the last four of its serial number, kept where the shell reads it",
          r_nm.stdout.strip() == "cyberslate-8ab7.local" and kept == "cyberslate-8ab7", f"{r_nm.stdout!r} {kept!r}")
    open(f"{sb['home']}/config/ssh-name", "w").write("desk\n")
    check("2h. a name the owner set is the name", run_sh(sb, "name").stdout.strip() == "desk.local")
    os.makedirs(f"{sb['dir']}/bin/sshd", exist_ok=True)
    write_exec(f"{sb['dir']}/bin/sshd/kmdns", f'#!/bin/sh\necho "mock-kmdns $1" >> "{sb["events"]}"\nexec sleep 30\n')
    write_exec(f"{sb['bin']}/pidof", '#!/bin/sh\n[ -f "$PIDOF_SSHD" ] && [ "$1" = sshd ] && echo 4242\n')
    sb["env"]["PIDOF_SSHD"] = f"{sb['tmp']}/sshd-runs"
    run_sh(sb, "kmdns"); time.sleep(0.3)
    none = "mock-kmdns" not in open(sb["events"]).read()
    open(sb["env"]["PIDOF_SSHD"], "w").close()
    run_sh(sb, "kmdns"); time.sleep(0.5)
    run_sh(sb, "kmdns"); time.sleep(0.3)   # (asked again: it runs already)
    ev_k = open(sb["events"]).read()
    kp = f"{sb['tmp']}/kmdns.pid"
    check("2i. the name is answered for only while SSH runs, and by one responder",
          none and ev_k.count("mock-kmdns desk") == 1 and os.path.exists(kp), ev_k)
    try: os.kill(int(open(kp).read().strip()), 15)
    except Exception: pass

    # ---- 3. Settings › Start up UI driving kobo-startup.sh on/off --------------------------------------------------
    sb_ui = make_sandbox(f"{td}/sb-ui")
    ui_env = {
        "PATH": sb_ui["env"]["PATH"],
        "CYBERSLATE_KOBO_RCS": sb_ui["rcs"],
        "CYBERSLATE_STARTUP_SH": f"{sb_ui['dir']}/kobo-startup.sh",
        "CYBERSLATE_BOOT_ARMING": sb_ui["env"]["CYBERSLATE_BOOT_ARMING"],
        "CYBERSLATE_STARTUP_ARMED": sb_ui["env"]["CYBERSLATE_STARTUP_ARMED"],
        "CYBERSLATE_BOOT_FALLBACK": sb_ui["env"]["CYBERSLATE_BOOT_FALLBACK"],
    }
    s3 = drive.Slate("startup", host=host, env=ui_env, wait=1.8)
    # Two side-by-side landscape cards on 1024x758: Kobo (left: x=270, y=280), CyberSlate (right: x=755, y=280)
    s3.tap(270, 280, wait=1.2)
    check("3a. Settings › Start up -> Kobo writes start=kobo and removes hook",
          "start=kobo" in open(f"{s3.home}/config/startup.conf").read()
          and "# cyberslate-kobo-hook" not in open(sb_ui["rcs"]).read())
    s3.tap(755, 280, wait=1.2)
    check("3b. Settings › Start up -> CyberSlate writes start=only and installs hook",
          "start=only" in open(f"{s3.home}/config/startup.conf").read()
          and "# cyberslate-kobo-hook" in open(sb_ui["rcs"]).read())
    s3.close()

    # ---- 4. kobo-startup.sh boot safety contract -------------------------------------------------------------------
    sb_b = make_sandbox(f"{td}/sb-boot")
    # 4a. KOBO file escape hatch
    open(sb_b["env"]["CYBERSLATE_KOBO_FILE"], "w").write("")
    r_k1 = run_sh(sb_b, "boot")
    check("4a. /mnt/onboard/KOBO escape hatch returns 1 (stock Kobo UI)", r_k1.returncode == 1)
    os.unlink(sb_b["env"]["CYBERSLATE_KOBO_FILE"])

    # 4b. /mnt/onboard/cyberslate/KOBO escape hatch
    open(sb_b["env"]["CYBERSLATE_KOBO_FILE2"], "w").write("")
    r_k2 = run_sh(sb_b, "boot")
    check("4b. cyberslate/KOBO escape hatch returns 1", r_k2.returncode == 1)
    os.unlink(sb_b["env"]["CYBERSLATE_KOBO_FILE2"])

    # 4c. Missing binary returns 1
    os.rename(f"{sb_b['dir']}/bin/cyberslate", f"{sb_b['dir']}/bin/cyberslate.bak")
    r_mb = run_sh(sb_b, "boot")
    check("4c. missing bin/cyberslate returns 1", r_mb.returncode == 1)
    os.rename(f"{sb_b['dir']}/bin/cyberslate.bak", f"{sb_b['dir']}/bin/cyberslate")

    # 4d. First boot arms failsafe and returns 0
    r_b1 = run_sh(sb_b, "boot")
    time.sleep(0.3)
    kill_sandbox_bg(sb_b)
    check("4d. clean boot writes boot-arming + startup-armed and returns 0",
          r_b1.returncode == 0
          and os.path.exists(sb_b["env"]["CYBERSLATE_BOOT_ARMING"])
          and os.path.exists(sb_b["env"]["CYBERSLATE_STARTUP_ARMED"]))

    # 4e. Reboot where boot-arming survived (no RAM startup-armed): clears boot-arming, writes fallback, returns 1
    os.unlink(sb_b["env"]["CYBERSLATE_STARTUP_ARMED"])
    r_b2 = run_sh(sb_b, "boot")
    check("4e. boot-once failsafe: stale boot-arming clears itself and returns 1",
          r_b2.returncode == 1
          and not os.path.exists(sb_b["env"]["CYBERSLATE_BOOT_ARMING"])
          and os.path.exists(sb_b["env"]["CYBERSLATE_BOOT_FALLBACK"]))

    # ---- 5. Guard watchdog: crash loop & heartbeat stall -----------------------------------------------------------
    sb_g1 = make_sandbox(f"{td}/sb-guard-crash")
    # Make mock cyberslate exit immediately to trigger crash loop
    write_exec(f"{sb_g1['dir']}/bin/cyberslate", f'#!/bin/sh\necho "crash-app" >> "{sb_g1["events"]}"\nexit 1\n')
    g1 = subprocess.Popen(["/bin/sh", f"{sb_g1['dir']}/kobo-startup.sh", "guard"], env=sb_g1["env"],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok_g1 = wait_for(lambda: os.path.exists(sb_g1["env"]["CYBERSLATE_BOOT_FALLBACK"]) and "mock-stock-kobo" in events(sb_g1), timeout=8.0)
    g1.terminate()
    try:
        g1.wait(3)
    except subprocess.TimeoutExpired:
        g1.kill()
    kill_sandbox_bg(sb_g1)
    check("5a. guard crash-loop (>max_crash) falls back to stock Kobo UI", ok_g1)

    sb_g2 = make_sandbox(f"{td}/sb-guard-stall")
    # Keep a live app PID in a separate subshell so it doesn't stay a zombie child of Python when killed
    app_pid = int(subprocess.check_output(["/bin/sh", "-c", "sleep 30 >/dev/null 2>&1 & echo $!"], text=True).strip())
    open(sb_g2["env"]["CYBERSLATE_APP_PID"], "w").write(f"{app_pid}\n")
    hb2 = sb_g2["env"]["CYBERSLATE_HEARTBEAT"]
    open(hb2, "w").write("stale\n")
    old_t = time.time() - 60
    os.utime(hb2, (old_t, old_t))
    g2 = subprocess.Popen(["/bin/sh", f"{sb_g2['dir']}/kobo-startup.sh", "guard"], env=sb_g2["env"],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok_g2 = wait_for(lambda: os.path.exists(sb_g2["env"]["CYBERSLATE_BOOT_FALLBACK"]) and "mock-stock-kobo" in events(sb_g2), timeout=8.0)
    g2.terminate()
    try:
        os.kill(app_pid, 15)
    except OSError:
        pass
    try:
        g2.wait(3)
    except subprocess.TimeoutExpired:
        g2.kill()
    kill_sandbox_bg(sb_g2)
    check("5b. guard heartbeat stall falls back to stock Kobo UI", ok_g2)

    # A wake from a sleep: the heartbeat is as old as the sleep was at the guard's first look, and the shell beats
    # again right after. That is not a stall (it sent a slate that had slept 12 minutes back to stock Kobo).
    sb_g3 = make_sandbox(f"{td}/sb-guard-wake")
    app_pid3 = int(subprocess.check_output(["/bin/sh", "-c", "sleep 30 >/dev/null 2>&1 & echo $!"], text=True).strip())
    open(sb_g3["env"]["CYBERSLATE_APP_PID"], "w").write(f"{app_pid3}\n")
    hb3 = sb_g3["env"]["CYBERSLATE_HEARTBEAT"]
    open(hb3, "w").write("asleep\n")
    old_t = time.time() - 735
    os.utime(hb3, (old_t, old_t))
    g3 = subprocess.Popen(["/bin/sh", f"{sb_g3['dir']}/kobo-startup.sh", "guard"], env=sb_g3["env"],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    slog = lambda: open(sb_g3["env"]["CYBERSLATE_STARTUP_LOG"]).read() if os.path.exists(sb_g3["env"]["CYBERSLATE_STARTUP_LOG"]) else ""
    looked = wait_for(lambda: "looking once more" in slog(), timeout=5.0)
    open(hb3, "w").write("awake\n")   # (the shell's first beat after the wake)
    time.sleep(3.5)                    # three more looks of the guard
    ok_g3 = looked and not os.path.exists(sb_g3["env"]["CYBERSLATE_BOOT_FALLBACK"]) and "mock-stock-kobo" not in events(sb_g3) and g3.poll() is None
    g3.terminate()
    try:
        os.kill(app_pid3, 15)
    except OSError:
        pass
    try:
        g3.wait(3)
    except subprocess.TimeoutExpired:
        g3.kill()
    kill_sandbox_bg(sb_g3)
    check("5c. a heartbeat as old as a sleep, beating again after the wake: looked at twice, no fallback", ok_g3, slog()[-300:])

    # ---- 6. kobo / poweroff / reboot actions & nickel-hardware-status FIFO lifecycle -------------------------------
    sb_act = make_sandbox(f"{td}/sb-act")
    nf = sb_act["env"]["CYBERSLATE_NICKEL_FIFO"]
    os.mkfifo(nf)
    # boot/launch mutes the FIFO to /dev/null so udev helpers never block when Nickel is stopped
    run_sh(sb_act, "boot")
    wait_for(lambda: os.path.islink(nf) and os.readlink(nf) == "/dev/null", timeout=3.0)
    kill_sandbox_bg(sb_act)
    check("6a. launch replaces readerless nickel-hardware-status FIFO with /dev/null symlink",
          os.path.islink(nf) and os.readlink(nf) == "/dev/null")
    r_kobo = run_sh(sb_act, "kobo")
    import stat as _stat
    check("6b. `kobo` marks kobo-chosen, restores real FIFO, and starts stock Kobo UI",
          r_kobo.returncode == 0
          and os.path.exists(sb_act["env"]["CYBERSLATE_KOBO_CHOSEN"])
          and os.path.exists(nf) and _stat.S_ISFIFO(os.lstat(nf).st_mode)
          and "mock-stock-kobo" in events(sb_act))
    r_po = run_sh(sb_act, "poweroff")
    check("6c. `poweroff` stops CyberSlate cleanly and calls poweroff",
          r_po.returncode == 0 and "mock-poweroff" in events(sb_act))
    r_rb = run_sh(sb_act, "reboot")
    check("6d. `reboot` stops CyberSlate cleanly and calls reboot",
          r_rb.returncode == 0 and "mock-reboot" in events(sb_act))

    # ---- 7. Power off and Restart in the power pop-up: the power daemon's to do while it answers; with none
    #         answering, the shell runs the script itself ---------------------------------------------------------------
    def popup(name, wait_ms="60000"):
        """The shell on the real power daemon, each with a stand-in for the script of its own (what it ran is in
        .by_shell(), .by_daemon()), and the power button held: the power pop-up is up. (evdev: the shell listens to
        its daemons only with its own devices for input.)"""
        d = f"{td}/{name}"
        os.makedirs(d)
        for who in ("shell", "daemon"):
            write_exec(f"{d}/{who}.sh", f'#!/bin/sh\necho "$1" >> "{d}/{who}.ran"\n')
        s = drive.Slate("apps", host=host, powerd="real", evdev=True, wait=0.5, files={"config/startup.conf": "start=apps\n"},
                        powerd_env={"CYBERSLATE_STARTUP_SH": f"{d}/daemon.sh", "CYBERSLATE_POWERD_FADE_MS": "300"},
                        env={"CYBERSLATE_STARTUP_SH": f"{d}/shell.sh", "CYBERSLATE_SSH_PID": "/nonexistent/no-sshd.pid",
                             "CYBERSLATE_DOWN_WAIT_MS": wait_ms})
        ran = lambda who: open(f"{d}/{who}.ran").read().split() if os.path.exists(f"{d}/{who}.ran") else []
        s.by_shell, s.by_daemon = (lambda: ran("shell")), (lambda: ran("daemon"))
        s.wait_log("loaded ", 6.0)
        s.wait_log("standby: stayed by", 3.0)   # (the shell's first word to the daemon: it listens to it by then)
        s.d.cmd("light set 12")
        s.mark(); s.power(secs=0.6, wait=0)   # (held: the stand-in daemon's hold is 280 ms)
        s.up = s.wait_log("open power_opts", since=True)
        return s

    def ended(s, secs=5.0):
        try: return s.p.wait(secs) is not None
        except subprocess.TimeoutExpired: return False

    s7 = popup("off-daemon", wait_ms="5000")
    try:
        e0 = len(s7.d.events)
        s7.press("Power off", wait=0.3)
        s7.press("Tap again", wait=0)
        asked = s7.wait_log("power: asked of the power daemon (poweroff)", 6.0, since=True)
        told = s7.d.wait_event("poweroff", start=e0)
        ran = wait_for(lambda: s7.by_daemon() == ["poweroff"], 4.0)
        check("7a. Power off, the daemon up: asked of it; it tells, puts the light out and runs the script, once",
              s7.up and asked and told == "poweroff" and ran and open(s7.d.fl_file).read().strip() == "0",
              f"up={s7.up} asked={asked} told={told!r} daemon={s7.by_daemon()} log={s7.since()[-300:]}")
        check("7b. … and the shell runs nothing itself: it stays up, saying so, for the script to stop it",
              s7.by_shell() == [] and s7.p.poll() is None and s7.sees("Turning off"), f"shell={s7.by_shell()} poll={s7.p.poll()}")
        went = wait_for(lambda: s7.by_shell() == ["poweroff"], 12.0) and ended(s7)
        check("7c. the daemon said it would and the shell still runs seconds later: the shell runs the script itself, and ends",
              went and s7.logged("after the power daemon was asked: the shell does it") and s7.by_daemon() == ["poweroff"],
              f"shell={s7.by_shell()} daemon={s7.by_daemon()} log={s7.logtext()[-300:]}")
    finally:
        s7.close()

    s7 = popup("restart-silent")
    try:
        os.kill(s7.d.p.pid, signal.SIGSTOP)   # (the daemon is there and takes the question, and never answers)
        s7.press("Restart", wait=0.3)
        s7.press("Tap again", wait=0)
        went = wait_for(lambda: s7.by_shell() == ["reboot"], 8.0) and ended(s7)
        check("7d. Restart, the daemon not answering: the shell runs the script itself, and ends",
              s7.up and went and s7.logged("no power daemon answers: the shell does it") and s7.by_daemon() == [],
              f"up={s7.up} shell={s7.by_shell()} daemon={s7.by_daemon()} log={s7.logtext()[-300:]}")
    finally:
        s7.d.p.kill()
        s7.close()

    s7 = popup("off-none")
    try:
        s7.d.p.kill(); s7.d.p.wait()
        os.unlink(s7.d.sock_path)             # (no daemon at all)
        s7.press("Power off", wait=0.3)
        s7.press("Tap again", wait=0)
        went = wait_for(lambda: s7.by_shell() == ["poweroff"], 8.0) and ended(s7)
        check("7e. Power off with no daemon: the shell runs the script itself, and ends",
              s7.up and went and s7.logged("no power daemon answers: the shell does it") and s7.by_daemon() == [],
              f"up={s7.up} shell={s7.by_shell()} daemon={s7.by_daemon()} log={s7.logtext()[-300:]}")
    finally:
        s7.close()

print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
