#!/usr/bin/env python3
"""
tests/startup-test.py — Phase 1 CyberSlate-only boot, boot-once failsafe, heartbeat watchdog, Settings › Start up
toggle, Settings › Kindle on-demand launch, and clean reclaim-on-return tests on the Mac (zero device dependency).

Exercises the real cyberslate-host binary and real device/startup.sh against a sandboxed mock Upstart/mntroot/lipc
environment.
Usage: python3 -I tests/startup-test.py [BUILD_DIR/cyberslate-host]
"""
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import time

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive

host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
OUR_SH = f"{root}/device/startup.sh"

ok = []
def check(name, cond, why=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else f"   ({why})"))


def write_exec(path, body):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(body)
    os.chmod(path, 0o755)


def make_sandbox(td):
    """Build a self-contained mock Kindle environment for device/startup.sh."""
    sb = {
        "bin": f"{td}/bin",
        "dir": f"{td}/kapps",
        "home": f"{td}/home",
        "upstart": f"{td}/etc-upstart",
        "varlocal": f"{td}/var-local",
        "tmp": f"{td}/tmp",
        "events": f"{td}/events.log",
        "states": f"{td}/states",
        "lab_state": f"{td}/states/lab126_gui",
        "fw_state": f"{td}/states/framework",
        "x_state": f"{td}/states/x",
        "pd_state": f"{td}/states/powerd",
        "wifid_state": f"{td}/states/wifid",
        "cmd_state": f"{td}/states/cmd",
        "tzd_state": f"{td}/states/tzd",
        "powerd_state": f"{td}/powerd.state",
        "cpu_gov": f"{td}/scaling_governor",
        "mnt_fail": f"{td}/mntroot.fail",
    }
    for k in ("bin", "dir", "home", "upstart", "varlocal", "tmp", "states"):
        os.makedirs(sb[k], exist_ok=True)
    os.makedirs(f"{sb['dir']}/bin", exist_ok=True)
    shutil.copy2(OUR_SH, f"{sb['dir']}/startup.sh")
    os.chmod(f"{sb['dir']}/startup.sh", 0o755)

    for j, pid in [
        ("lab126_gui", 100), ("framework", 101), ("x", 90), ("powerd", 80),
        ("wifid", 70), ("cmd", 71), ("tzd", 72),
        ("minervad", 201), ("odot", 202), ("logmgr", 203), ("battstressd", 204),
        ("dynconfig", 205), ("appmgrd", 206), ("registrationd", 207), ("todo", 208),
        ("btmanagerd", 301), ("volumd", 302), ("mtp", 303), ("broadcastd", 304),
        ("acsbtfd", 305), ("audiomgrd", 306), ("ipcservicemanager", 307),
    ]:
        open(f"{sb['states']}/{j}", "w").write(f"{j} start/running, process {pid}\n")
    open(sb["powerd_state"], "w").write("active\n")
    open(sb["cpu_gov"], "w").write("performance\n")

    # Mock mntroot
    write_exec(f"{sb['bin']}/mntroot", f"""#!/bin/sh
echo "mntroot $*" >> "{sb['events']}"
[ -f "{sb['mnt_fail']}" ] && [ "$1" = rw ] && exit 1
exit 0
""")
    # Mock initctl (tracks per-job state files realistically)
    write_exec(f"{sb['bin']}/initctl", f"""#!/bin/sh
echo "initctl $*" >> "{sb['events']}"
cmd=$1
shift
ST="{sb['states']}"
case "$cmd" in
status)
    if [ -f "$ST/$1" ]; then cat "$ST/$1"; else echo "$1 stop/waiting"; fi
    ;;
stop)
    [ "$1" = "--no-wait" ] || [ "$1" = "-n" ] && shift
    echo "$1 stop/waiting" > "$ST/$1"
    [ "$1" = "lab126_gui" ] && echo "framework stop/waiting" > "$ST/framework"
    ;;
start)
    echo "$1 start/running, process 250" > "$ST/$1"
    [ "$1" = "lab126_gui" ] && echo "framework start/running, process 251" > "$ST/framework"
    ;;
reload-configuration)
    ;;
esac
exit 0
""")
    # Mock lipc-* / send-broadcast / poweroff / reboot
    write_exec(f"{sb['bin']}/lipc-set-prop", f'#!/bin/sh\necho "lipc-set-prop $*" >> "{sb["events"]}"\nexit 0\n')
    write_exec(f"{sb['bin']}/lipc-send-event", f'#!/bin/sh\necho "lipc-send-event $*" >> "{sb["events"]}"\nexit 0\n')
    write_exec(f"{sb['bin']}/send-broadcast", f'#!/bin/sh\necho "send-broadcast $*" >> "{sb["events"]}"\nexit 0\n')
    write_exec(f"{sb['bin']}/poweroff", f'#!/bin/sh\necho "mock-poweroff" >> "{sb["events"]}"\nexit 0\n')
    write_exec(f"{sb['bin']}/reboot", f'#!/bin/sh\necho "mock-reboot" >> "{sb["events"]}"\nexit 0\n')
    write_exec(f"{sb['bin']}/lipc-get-prop", f"""#!/bin/sh
case "$*" in
*"powerd state"*) cat "{sb['powerd_state']}" ;;
*) echo "" ;;
esac
exit 0
""")
    # Mock binaries in CYBERSLATE_DIR/bin + launch.sh
    write_exec(f"{sb['dir']}/bin/cyberslate", f"""#!/bin/sh
echo "mock-cyberslate $*" >> "{sb['events']}"
case "$1" in splash|has) exit 0 ;; esac
sleep 60
""")
    write_exec(f"{sb['dir']}/bin/cyberslate-kaf", f"""#!/bin/sh
echo "mock-kaf started" >> "{sb['events']}"
trap 'echo "mock-kaf stopped" >> "{sb["events"]}"; kill $sp 2>/dev/null; exit 0' TERM INT
sleep 60 &
sp=$!
wait $sp
""")
    write_exec(f"{sb['dir']}/launch.sh", f"""#!/bin/sh
echo "launch.sh $*" >> "{sb['events']}"
exit 0
""")

    env = dict(os.environ)
    env["PATH"] = f"{sb['bin']}:{env.get('PATH', '')}"
    env["CYBERSLATE_DIR"] = sb["dir"]
    env["CYBERSLATE_HOME"] = sb["home"]
    env["CYBERSLATE_UPSTART_DIR"] = sb["upstart"]
    env["CYBERSLATE_STARTUP_SH"] = f"{sb['dir']}/startup.sh"
    env["CYBERSLATE_BOOT_ARMING"] = f"{sb['varlocal']}/boot-arming"
    env["CYBERSLATE_STARTUP_ARMED"] = f"{sb['tmp']}/startup-armed"
    env["CYBERSLATE_BOOT_FALLBACK"] = f"{sb['tmp']}/boot-fallback"
    env["CYBERSLATE_KINDLE_CHOSEN"] = f"{sb['tmp']}/kindle-chosen"
    env["CYBERSLATE_KINDLE_SIDE"] = f"{sb['tmp']}/kindle-side"
    env["CYBERSLATE_KINDLE_FILE"] = f"{sb['dir']}/KINDLE"
    env["CYBERSLATE_ROOT_KINDLE_FILE"] = f"{sb['tmp']}/root-KINDLE"
    env["CYBERSLATE_EMERGENCY_FILE"] = f"{sb['tmp']}/emergency.sh"
    env["CYBERSLATE_HEARTBEAT"] = f"{sb['tmp']}/heartbeat"
    env["CYBERSLATE_GUARD_PID"] = f"{sb['tmp']}/guard.pid"
    env["CYBERSLATE_KAF_PID"] = f"{sb['tmp']}/kaf.pid"
    env["CYBERSLATE_APP_PID"] = f"{sb['tmp']}/app.pid"
    env["CYBERSLATE_WATCH_PID"] = f"{sb['tmp']}/watch.pid"
    env["CYBERSLATE_DEPLOY_DIR"] = f"{sb['dir']}/.deploy"
    env["CYBERSLATE_KPP_STARTED"] = f"{sb['tmp']}/kppmainapp_started"
    env["CYBERSLATE_SPLASH_STARTED"] = f"{sb['tmp']}/KPP_SPLASH_STARTED"
    env["CYBERSLATE_CPU_GOV"] = sb["cpu_gov"]
    env["CYBERSLATE_STARTUP_LOG"] = f"{sb['home']}/logs/startup.txt"
    env["CYBERSLATE_GUARD_POLL"] = "1"
    env["CYBERSLATE_GUARD_STALL"] = "3"
    env["CYBERSLATE_GUARD_MAX_CRASH"] = "2"
    env["CYBERSLATE_RECLAIM_DELAY"] = "0"
    env["CYBERSLATE_RECLAIM_LOCK"] = f"{sb['tmp']}/reclaim.lock"
    env["CYBERSLATE_SPLASH_FIFO"] = f"{sb['tmp']}/splash.fifo"
    env["CYBERSLATE_SPLASH_PID"] = f"{sb['tmp']}/splash.pid"
    env["CYBERSLATE_HFP_PID"] = f"{sb['tmp']}/hfp.pid"
    env["CYBERSLATE_HFP_STOPPING"] = f"{sb['tmp']}/hfp.stopping"
    sb["env"] = env
    return sb


def kill_sandbox_bg(sb):
    for pf in ("guard.pid", "kaf.pid", "watch.pid", "app.pid"):
        p = f"{sb['tmp']}/{pf}"
        if os.path.exists(p):
            try:
                os.kill(int(open(p).read().strip()), 15)
            except Exception:
                pass


def run_our(sb, *args, check_rc=False):
    r = subprocess.run(["/bin/sh", f"{sb['dir']}/startup.sh", *args], env=sb["env"], capture_output=True, text=True)
    if check_rc and r.returncode != 0:
        raise AssertionError(f"startup.sh {args} failed ({r.returncode}): {r.stdout}\n{r.stderr}")
    return r


def events_text(sb):
    return open(sb["events"]).read() if os.path.exists(sb["events"]) else ""


def clear_events(sb):
    open(sb["events"], "w").close()


def wait_for(fn, timeout=5.0, step=0.1):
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
    s = drive.Slate("apps", host=host, env={"CYBERSLATE_BOOT_ARMING": arm1, "CYBERSLATE_HEARTBEAT": hb1, "CYBERSLATE_HEARTBEAT_S": "1"}, wait=1.8)
    check("1a. first frame alone does NOT clear boot-arming", os.path.exists(arm1))
    s._line("radio 401")
    s._line("vis 0")
    time.sleep(0.5)
    check("1b. non-user events (radio/vis) do NOT clear boot-arming", os.path.exists(arm1))
    # Heartbeat must be written and advancing
    hb_a = open(hb1).read().strip() if os.path.exists(hb1) else ""
    wait_for(lambda: os.path.exists(hb1) and open(hb1).read().strip() != hb_a, timeout=2.5)
    hb_b = open(hb1).read().strip() if os.path.exists(hb1) else ""
    check("1c. runtime heartbeat written and advancing while awake", bool(hb_a) and bool(hb_b) and hb_a != hb_b, f"{hb_a!r} -> {hb_b!r}")
    # Real user tap clears boot-arming
    s.tap(379, 980, wait=0.6)   # empty margin tap
    check("1d. real user touch after frame clears boot-arming", not os.path.exists(arm1) and s.logged("boot confirmed (frame + user input)"))
    s.close()

    # Power-button tap (powerkey 1) also clears boot-arming after first frame
    arm2 = f"{td}/arm2/boot-arming"
    os.makedirs(os.path.dirname(arm2), exist_ok=True)
    open(arm2, "w").write("armed\n")
    s2 = drive.Slate("apps", host=host, env={"CYBERSLATE_BOOT_ARMING": arm2}, wait=1.5)
    check("1e. boot-arming stays armed before key/button", os.path.exists(arm2))
    s2._line("key pagedown")
    time.sleep(0.5)
    check("1f. real key event after frame clears boot-arming", not os.path.exists(arm2))
    s2.close()

    # ---- 2. Settings › Start up UI + startup.sh on/off via spawn() -----------------------------------------------
    sb = make_sandbox(f"{td}/sb-ui")
    # Seed an older cyberslate-watch.conf without boot-fallback guard to verify patching
    open(f"{sb['upstart']}/cyberslate-watch.conf", "w").write("start on started lab126_gui\nexec /mnt/us/cyberslate/bin/cyberslate watch\n")
    ui_env = {
        "PATH": sb["env"]["PATH"],
        "CYBERSLATE_UPSTART_DIR": sb["upstart"],
        "CYBERSLATE_STARTUP_SH": f"{sb['dir']}/startup.sh",
        "CYBERSLATE_BOOT_ARMING": sb["env"]["CYBERSLATE_BOOT_ARMING"],
        "CYBERSLATE_STARTUP_LOG": sb["env"]["CYBERSLATE_STARTUP_LOG"],
        "CYBERSLATE_DIR": sb["dir"],
    }
    # Link fonts/dict/py etc. into sb["dir"] so cyberslate-host loads cleanly from sb["dir"]
    for sub in ("fonts", "dict", "skills", "icons", "pictures", "pages", "py", "pyapps", "vibe", "examples"):
        os.symlink(f"{root}/device/{sub}" if os.path.exists(f"{root}/device/{sub}") else f"{root}/{sub}", f"{sb['dir']}/{sub}")
    su = drive.Slate("startup", host=host, env=ui_env, wait=1.5)
    # Tap Card 2: CyberSlate only (y = 88 + 64 + 2*(186+16) + 93 = 649)
    su.tap(379, 649, wait=1.2)
    job_file = f"{sb['upstart']}/cyberslate-startup.conf"
    conf_p = f"{su.home}/config/startup.conf"
    conf_txt = open(conf_p).read() if os.path.exists(conf_p) else ""
    check("2a. Start up › CyberSlate only installs cyberslate-startup.conf and sets start=only",
          os.path.isfile(job_file) and "start=only" in conf_txt, f"job={os.path.isfile(job_file)} conf={conf_txt!r}")
    check("2b. startup.sh on patches cyberslate-watch.conf with boot-fallback and KINDLE guards",
          "/tmp/cyberslate/boot-fallback" in open(f"{sb['upstart']}/cyberslate-watch.conf").read()
          and "/mnt/us/KINDLE" in open(f"{sb['upstart']}/cyberslate-watch.conf").read())
    check("2c. startup.sh on remounts / rw then ro", "mntroot rw" in events_text(sb) and "mntroot ro" in events_text(sb))
    # Create a stale arming marker, then switch back to Apps (Card 1: y = 88 + 64 + 202 + 93 = 447)
    open(sb["env"]["CYBERSLATE_BOOT_ARMING"], "w").write("stale\n")
    su.tap(379, 447, wait=1.2)
    conf_txt = open(conf_p).read()
    check("2d. switching back to Apps removes cyberslate-startup.conf, clears boot-arming, sets start=apps",
          not os.path.exists(job_file) and not os.path.exists(sb["env"]["CYBERSLATE_BOOT_ARMING"]) and "start=apps" in conf_txt,
          f"job={os.path.exists(job_file)} conf={conf_txt!r}")
    # Simulate mntroot rw failure: tapping CyberSlate only must NOT falsely set start=only
    open(sb["mnt_fail"], "w").write("1")
    su.tap(379, 649, wait=1.2)
    conf_txt = open(conf_p).read()
    check("2e. failed mntroot rw refuses start=only and leaves start=apps",
          "start=apps" in conf_txt and not os.path.exists(job_file), conf_txt)
    su.close()
    kill_sandbox_bg(sb)

    # ---- 3. device/startup.sh boot & all escape hatches ----------------------------------------------------------
    sb3 = make_sandbox(f"{td}/sb-boot")
    try:
        # 3a. Normal boot: arms boot-arming + startup-armed, stops lab126_gui, spawns launcher
        run_our(sb3, "boot", "lab126_gui", check_rc=True)
        check("3a. boot writes boot-arming + startup-armed and holds back lab126_gui",
              os.path.isfile(sb3["env"]["CYBERSLATE_BOOT_ARMING"])
              and os.path.isfile(sb3["env"]["CYBERSLATE_STARTUP_ARMED"])
              and "initctl stop --no-wait lab126_gui" in events_text(sb3), events_text(sb3))
        # Wait for detached launch to clear splash, drop CPU gov, start kaf + watch + Apps
        launched = wait_for(
            lambda: "launch.sh apps checked" in events_text(sb3)
            and "bootSplashCleanup" in events_text(sb3)
            and "mock-kaf started" in events_text(sb3)
            and open(sb3["cpu_gov"]).read().strip() == "ondemand",
            timeout=5.0,
        )
        check("3b. detached launcher stops early Amazon UI, sends bootSplashCleanup, drops CPU gov to ondemand, starts kaf + watch + Apps",
              launched and "bootactions stop 1" in events_text(sb3) and "mock-kaf started" in events_text(sb3)
              and open(sb3["cpu_gov"]).read().strip() == "ondemand", events_text(sb3))
        # 3c. Second event in SAME boot (starting framework while startup-armed is in RAM) holds framework back cleanly
        clear_events(sb3)
        run_our(sb3, "boot", "framework", check_rc=True)
        check("3c. second starting framework in same boot holds back framework without tripping failsafe",
              "initctl stop --no-wait framework" in events_text(sb3)
              and not os.path.exists(sb3["env"]["CYBERSLATE_BOOT_FALLBACK"])
              and os.path.exists(sb3["env"]["CYBERSLATE_BOOT_ARMING"]), events_text(sb3))
    finally:
        kill_sandbox_bg(sb3)

    # 3d. Simulated 40 s power-hold reboot after unconfirmed boot (RAM cleared, boot-arming still on disk!)
    sb4 = make_sandbox(f"{td}/sb-failsafe")
    open(sb4["env"]["CYBERSLATE_BOOT_ARMING"], "w").write("unconfirmed\n")
    run_our(sb4, "boot", "lab126_gui", check_rc=True)
    run_our(sb4, "boot", "framework", check_rc=True)
    check("3d. boot-once failsafe: clears boot-arming, sets boot-fallback, stands aside on lab126_gui & framework",
          not os.path.exists(sb4["env"]["CYBERSLATE_BOOT_ARMING"])
          and os.path.exists(sb4["env"]["CYBERSLATE_BOOT_FALLBACK"])
          and "initctl stop" not in events_text(sb4)
          and "launch.sh" not in events_text(sb4), events_text(sb4))

    # 3e-h. Static & external escape hatches: kindle-chosen, KINDLE file, emergency.sh, missing binary
    for label, setup_fn, expect_fb in [
        ("3e. escape /tmp/cyberslate/kindle-chosen stands aside", lambda s: open(s["env"]["CYBERSLATE_KINDLE_CHOSEN"], "w").write("1"), False),
        ("3f. escape /mnt/us/cyberslate/KINDLE stands aside and sets boot-fallback", lambda s: open(s["env"]["CYBERSLATE_KINDLE_FILE"], "w").write("1"), True),
        ("3f2. escape /mnt/us/KINDLE stands aside and sets boot-fallback", lambda s: open(s["env"]["CYBERSLATE_ROOT_KINDLE_FILE"], "w").write("1"), True),
        ("3g. escape /mnt/us/emergency.sh stands aside and sets boot-fallback", lambda s: open(s["env"]["CYBERSLATE_EMERGENCY_FILE"], "w").write("#!/bin/sh\n"), True),
        ("3h. missing cyberslate-kaf binary stands aside and sets boot-fallback", lambda s: os.unlink(f"{s['dir']}/bin/cyberslate-kaf"), True),
    ]:
        sbe = make_sandbox(f"{td}/sb-esc-{label[:2]}")
        setup_fn(sbe)
        run_our(sbe, "boot", "lab126_gui", check_rc=True)
        fb_ok = (os.path.exists(sbe["env"]["CYBERSLATE_BOOT_FALLBACK"]) == expect_fb)
        check(label,
              not os.path.exists(sbe["env"]["CYBERSLATE_BOOT_ARMING"])
              and fb_ok
              and "initctl stop" not in events_text(sbe), events_text(sbe))

    # ---- 4. Settings › Kindle on-demand launch + Reclaim on return in cyberslate-host -------------------------------
    sb5 = make_sandbox(f"{td}/sb-kindle")
    for sub in ("fonts", "dict", "skills", "icons", "pictures", "pages", "py", "pyapps", "vibe", "examples"):
        os.symlink(f"{root}/device/{sub}" if os.path.exists(f"{root}/device/{sub}") else f"{root}/{sub}", f"{sb5['dir']}/{sub}")
    # Simulate active CyberSlate-only boot (lab126_gui stopped, startup-armed present, kaf running)
    open(sb5["lab_state"], "w").write("lab126_gui stop/waiting\n")
    open(sb5["fw_state"], "w").write("framework stop/waiting\n")
    open(sb5["env"]["CYBERSLATE_STARTUP_ARMED"], "w").write("")
    kaf_proc = subprocess.Popen(["/bin/sh", f"{sb5['dir']}/bin/cyberslate-kaf"], env=sb5["env"])
    open(sb5["env"]["CYBERSLATE_KAF_PID"], "w").write(f"{kaf_proc.pid}\n")
    try:
        k_env = {k: v for k, v in sb5["env"].items() if k != "CYBERSLATE_HOME"}
        # Open Settings in cyberslate-host, tap Kindle on page 1 (row 1 col 4: x=641, y=148)
        sk = drive.Slate("apps:utilities", host=host, env=k_env, wait=1.5)
        open(f"{sk.home}/config/startup.conf", "w").write("start=only\n")
        sk.tap(641, 148, wait=0.8)
        sk.tap(519, 812, wait=1.5)   # confirm "Open Kindle" in the blurred popup card
        got_kindle = wait_for(lambda: "initctl start lab126_gui" in events_text(sb5), timeout=4.0)
        check("4a. Settings › Kindle in CyberSlate-only mode stops cyberslate-kaf, touches kindle-chosen, starts lab126_gui",
              got_kindle and os.path.exists(sb5["env"]["CYBERSLATE_KINDLE_CHOSEN"])
              and "mock-kaf stopped" in events_text(sb5), events_text(sb5))
        sk.close()

        # Now simulate returning to CyberSlate (swipe up from Kindle → rossini apps launches with start=only + kindle-chosen)
        clear_events(sb5)
        open(sb5["env"]["CYBERSLATE_KPP_STARTED"], "w").write("1\n")
        seed_ret = f"{td}/seed-ret"
        os.makedirs(f"{seed_ret}/config", exist_ok=True)
        open(f"{seed_ret}/config/startup.conf", "w").write("start=only\n")
        sr = drive.Slate("apps", host=host, env=k_env, seed=seed_ret, wait=1.5)
        reclaimed = wait_for(lambda: "initctl stop lab126_gui" in events_text(sb5) and "mock-kaf started" in events_text(sb5), timeout=5.0)
        check("4b. returning to CyberSlate removes kppmainapp_started, stops lab126_gui, and restarts cyberslate-kaf",
              reclaimed
              and not os.path.exists(sb5["env"]["CYBERSLATE_KPP_STARTED"])
              and not os.path.exists(sb5["env"]["CYBERSLATE_KINDLE_CHOSEN"])
              and sr.logged("returned from Kindle in CyberSlate-only mode: stopping Amazon UI"), events_text(sb5))
        sr.close()
    finally:
        try: kaf_proc.terminate()
        except Exception: pass
        kill_sandbox_bg(sb5)

    # ---- 5. Runtime heartbeat watchdog (startup.sh guard) --------------------------------------------------------
    # 5a. Asleep (screenSaver): frozen heartbeat must NOT trigger fallback
    sb6 = make_sandbox(f"{td}/sb-guard-sleep")
    open(sb6["lab_state"], "w").write("lab126_gui stop/waiting\n")
    open(sb6["fw_state"], "w").write("framework stop/waiting\n")
    open(sb6["powerd_state"], "w").write("screenSaver\n")
    open(sb6["env"]["CYBERSLATE_HEARTBEAT"], "w").write("1 1\n")
    fake_app = subprocess.Popen(["/bin/sh", f"{sb6['dir']}/bin/cyberslate", "apps"], env=sb6["env"])
    open(sb6["env"]["CYBERSLATE_APP_PID"], "w").write(f"{fake_app.pid}\n")
    gproc = subprocess.Popen(["/bin/sh", f"{sb6['dir']}/startup.sh", "guard"], env=sb6["env"])
    try:
        time.sleep(3.5)   # longer than GUARD_STALL=3
        check("5a. guard ignores frozen heartbeat while Kindle is asleep (screenSaver)",
              "initctl start lab126_gui" not in events_text(sb6) and fake_app.poll() is None, events_text(sb6))
        # 5b. Wake up (active) with heartbeat still frozen -> guard kills app and falls back to stock Amazon UI!
        open(sb6["powerd_state"], "w").write("active\n")
        fell_back = wait_for(lambda: "initctl start lab126_gui" in events_text(sb6), timeout=8.0)
        check("5b. guard kills stalled app while awake and launches stock lab126_gui",
              fell_back and os.path.exists(sb6["env"]["CYBERSLATE_KINDLE_CHOSEN"]), events_text(sb6))
    finally:
        for p in (gproc, fake_app):
            try: p.terminate(); p.wait(timeout=2)
            except Exception: pass
        kill_sandbox_bg(sb6)

    # 5c. Repeated crash loop (> GUARD_MAX_CRASH=2) relaunches then falls back to stock Amazon UI
    sb7 = make_sandbox(f"{td}/sb-guard-crash")
    open(sb7["lab_state"], "w").write("lab126_gui stop/waiting\n")
    open(sb7["fw_state"], "w").write("framework stop/waiting\n")
    open(sb7["powerd_state"], "w").write("active\n")
    # No running APP_PID -> launch.sh runs (mock exits immediately without writing APP_PID) -> 3 crashes -> fallback!
    gproc2 = subprocess.Popen(["/bin/sh", f"{sb7['dir']}/startup.sh", "guard"], env=sb7["env"])
    try:
        fell_back2 = wait_for(lambda: "initctl start lab126_gui" in events_text(sb7), timeout=8.0)
        ev7 = events_text(sb7)
        check("5c. guard relaunches on crash and falls back to stock Kindle after repeated crashes",
              fell_back2 and ev7.count("launch.sh apps checked") == 2 and os.path.exists(sb7["env"]["CYBERSLATE_KINDLE_CHOSEN"]), ev7)
    finally:
        try: gproc2.terminate(); gproc2.wait(timeout=2)
        except Exception: pass
        kill_sandbox_bg(sb7)

    # 5d. A deploy's fresh stage holds the guard back; a stage left behind (a swap that failed) does not
    sb7d = make_sandbox(f"{td}/sb-guard-deploy")
    open(sb7d["lab_state"], "w").write("lab126_gui stop/waiting\n")
    open(sb7d["fw_state"], "w").write("framework stop/waiting\n")
    open(sb7d["powerd_state"], "w").write("active\n")
    stage = sb7d["env"]["CYBERSLATE_DEPLOY_DIR"]
    os.makedirs(stage, exist_ok=True)
    gproc3 = subprocess.Popen(["/bin/sh", f"{sb7d['dir']}/startup.sh", "guard"], env=sb7d["env"])
    try:
        time.sleep(3.5)
        held = "launch.sh apps checked" not in events_text(sb7d)
        old = time.time() - 20 * 60
        os.utime(stage, (old, old))
        back = wait_for(lambda: "launch.sh apps checked" in events_text(sb7d), timeout=8.0)
        check("5d. guard stands back during a deploy's swap, and watches again over a stage left behind",
              held and back, events_text(sb7d))
    finally:
        try: gproc3.terminate(); gproc3.wait(timeout=2)
        except Exception: pass
        kill_sandbox_bg(sb7d)

    # ---- 6. Phase 2.3 pure-Linux mode (cyberslate-powerd, stop x + stock powerd, restore on kindle/fallback) --------
    powerd_host = os.path.join(os.path.dirname(host), "cyberslate-powerd-host")
    if os.path.exists(powerd_host):
        sb8 = make_sandbox(f"{td}/sb-p23")
        shutil.copy2(powerd_host, f"{sb8['dir']}/bin/cyberslate-powerd")
        os.chmod(f"{sb8['dir']}/bin/cyberslate-powerd", 0o755)
        p23_sock = f"{sb8['tmp']}/powerd.sock"
        p23_fl = f"{sb8['tmp']}/fl"
        p23_bat = f"{sb8['tmp']}/bat"
        os.makedirs(p23_bat, exist_ok=True)
        open(p23_fl, "w").write("0\n")
        open(f"{p23_bat}/capacity", "w").write("80\n")
        open(f"{p23_bat}/voltage_now", "w").write("3900000\n")
        open(f"{p23_bat}/status", "w").write("Discharging\n")
        open(f"{sb8['tmp']}/ac", "w").write("0\n")
        sb8["env"].update({
            "CYBERSLATE_POWERD_PID": f"{sb8['tmp']}/powerd.pid",
            "CYBERSLATE_POWERD_SOCK": p23_sock,
            "CYBERSLATE_POWERD_LOG": f"{sb8['tmp']}/powerd.log",
            "CYBERSLATE_POWERD_FL_SYSFS": p23_fl,
            "CYBERSLATE_POWERD_BAT_DIR": p23_bat,
            "CYBERSLATE_POWERD_AC_ONLINE": f"{sb8['tmp']}/ac",
            "CYBERSLATE_POWERD_PWRKEY": "/dev/null",
            "CYBERSLATE_POWERD_NO_NETLINK": "1",
        })
        try:
            # 6a. boot + launch stops x, stock powerd & systemui, starts cyberslate-powerd (no cyberslate-kaf!), opens Apps
            run_our(sb8, "boot", "lab126_gui", check_rc=True)
            p23_ok = wait_for(
                lambda: os.path.exists(p23_sock) and "launch.sh apps checked" in events_text(sb8),
                timeout=6.0,
            )
            ev8 = events_text(sb8)
            check("6a. Phase 2.3 launch stops x, stock powerd & systemui, starts cyberslate-powerd (no kaf), opens Apps",
                  p23_ok and "initctl stop x" in ev8 and "initctl stop powerd" in ev8
                  and "initctl stop systemui" in ev8 and "mock-kaf started" not in ev8, ev8)
            # 6b. kindle stops cyberslate-powerd and restores stock powerd -> x -> lab126_gui
            clear_events(sb8)
            run_our(sb8, "kindle", check_rc=True)
            ev8k = events_text(sb8)
            check("6b. Phase 2.3 kindle stops cyberslate-powerd and starts stock powerd, x, and lab126_gui",
                  not os.path.exists(p23_sock)
                  and "initctl start powerd" in ev8k and "initctl start x" in ev8k and "initctl start lab126_gui" in ev8k,
                  ev8k)
            # 6c. reclaim stops lab126_gui, x, and stock powerd and restarts cyberslate-powerd + Apps
            clear_events(sb8)
            run_our(sb8, "reclaim", check_rc=True)
            ev8r = events_text(sb8)
            check("6c. Phase 2.3 reclaim stops lab126_gui, x, and stock powerd and restarts cyberslate-powerd + Apps",
                  os.path.exists(p23_sock)
                  and "initctl stop lab126_gui" in ev8r and "initctl stop x" in ev8r and "initctl stop powerd" in ev8r
                  and "launch.sh apps checked" in ev8r, ev8r)
        finally:
            try: run_our(sb8, "kindle")
            except Exception: pass
            kill_sandbox_bg(sb8)

    # ---- 7. Pure-Linux default netd + Amazon telemetry/bloat pruning (no CYBERSLATE_STARTUP_NETD needed!) -----------
    netd_host = os.path.join(os.path.dirname(host), "cyberslate-netd-host")
    if os.path.exists(powerd_host) and os.path.exists(netd_host):
        sb9 = make_sandbox(f"{td}/sb-p3")
        shutil.copy2(powerd_host, f"{sb9['dir']}/bin/cyberslate-powerd")
        shutil.copy2(netd_host, f"{sb9['dir']}/bin/cyberslate-netd")
        os.chmod(f"{sb9['dir']}/bin/cyberslate-powerd", 0o755)
        os.chmod(f"{sb9['dir']}/bin/cyberslate-netd", 0o755)
        p3_psock = f"{sb9['tmp']}/powerd.sock"
        p3_nsock = f"{sb9['tmp']}/netd.sock"
        p3_bat = f"{sb9['tmp']}/bat"
        os.makedirs(p3_bat, exist_ok=True)
        open(f"{sb9['tmp']}/fl", "w").write("0\n")
        open(f"{p3_bat}/capacity", "w").write("80\n")
        open(f"{p3_bat}/voltage_now", "w").write("3900000\n")
        open(f"{p3_bat}/status", "w").write("Discharging\n")
        open(f"{sb9['tmp']}/ac", "w").write("0\n")
        open(f"{sb9['tmp']}/wmt", "w").write("0\n")
        sb9["env"].update({
            "CYBERSLATE_POWERD_PID": f"{sb9['tmp']}/powerd.pid",
            "CYBERSLATE_POWERD_SOCK": p3_psock,
            "CYBERSLATE_POWERD_LOG": f"{sb9['tmp']}/powerd.log",
            "CYBERSLATE_POWERD_FL_SYSFS": f"{sb9['tmp']}/fl",
            "CYBERSLATE_POWERD_BAT_DIR": p3_bat,
            "CYBERSLATE_POWERD_AC_ONLINE": f"{sb9['tmp']}/ac",
            "CYBERSLATE_POWERD_PWRKEY": "/dev/null",
            "CYBERSLATE_POWERD_NO_NETLINK": "1",
            "CYBERSLATE_NETD_PID": f"{sb9['tmp']}/netd.pid",
            "CYBERSLATE_NETD_SOCK": p3_nsock,
            "CYBERSLATE_NETD_LOG": f"{sb9['tmp']}/netd.log",
            "CYBERSLATE_NETD_WPA_CONF": f"{sb9['tmp']}/wpa.conf",
            "CYBERSLATE_NETD_WPA_CTRL_DIR": f"{sb9['tmp']}/wpactrl",
            "CYBERSLATE_NETD_WMT_DEV": f"{sb9['tmp']}/wmt",
            "CYBERSLATE_NETD_WPA_BIN": "none",
            "CYBERSLATE_NETD_DHCP_CMD": "none",
            "CYBERSLATE_NETD_FLUSH_CMD": "true",
            "CYBERSLATE_NETD_INIT_OFF": "1",
        })
        try:
            run_our(sb9, "boot", "lab126_gui", check_rc=True)
            p3_ok = wait_for(
                lambda: os.path.exists(p3_psock) and os.path.exists(p3_nsock)
                and "initctl stop minervad" in events_text(sb9) and "initctl stop dynconfig" in events_text(sb9),
                timeout=6.0,
            )
            ev9 = events_text(sb9)
            check("7a. Default pure-Linux launch stops wifid/wifis/cmd/tzd + starts cyberslate-netd alongside cyberslate-powerd",
                  p3_ok and "initctl stop wifid" in ev9 and "initctl stop wifis" in ev9
                  and "initctl stop cmd" in ev9 and "initctl stop tzd" in ev9, ev9)
            check("7b. Launch prunes Amazon telemetry/cloud jobs while leaving BT (btmanagerd/broadcastd) and USB (volumd/mtp) untouched",
                  "initctl stop minervad" in ev9 and "initctl stop odot" in ev9
                  and "initctl stop dynconfig" in ev9 and "initctl stop appmgrd" in ev9
                  and "initctl stop btmanagerd" not in ev9 and "initctl stop volumd" not in ev9
                  and "initctl stop mtp" not in ev9 and "initctl stop broadcastd" not in ev9, ev9)
            clear_events(sb9)
            run_our(sb9, "kindle", check_rc=True)
            ev9k = events_text(sb9)
            dyn_i = ev9k.find("initctl start dynconfig")
            x_i = ev9k.find("initctl start x")
            check("7c. kindle stops cyberslate-netd and restores cmd/wifid/tzd, dynconfig (before x), appmgrd, powerd, x, lab126_gui",
                  not os.path.exists(p3_nsock) and "initctl start cmd" in ev9k
                  and "initctl start wifid" in ev9k and "initctl start tzd" in ev9k
                  and "initctl start appmgrd" in ev9k and dyn_i >= 0 and x_i > dyn_i
                  and "initctl start lab126_gui" in ev9k, ev9k)
        finally:
            try: run_our(sb9, "kindle")
            except Exception: pass
            kill_sandbox_bg(sb9)

    # ---- 8. Pure-Linux cyberslate-btd (stops Amazon BT/audio stack, starts cyberslate-btd, restores on kindle) ---------
    btd_host = os.path.join(os.path.dirname(host), "cyberslate-btd-host")
    if os.path.exists(powerd_host) and os.path.exists(netd_host) and os.path.exists(btd_host):
        sb10 = make_sandbox(f"{td}/sb-p4")
        shutil.copy2(powerd_host, f"{sb10['dir']}/bin/cyberslate-powerd")
        shutil.copy2(netd_host, f"{sb10['dir']}/bin/cyberslate-netd")
        # Wrap cyberslate-btd-host with --off so it binds sockets cleanly without /dev/stpbt on macOS
        open(f"{sb10['dir']}/bin/cyberslate-btd", "w").write(
            f"#!/bin/sh\nexec \"{btd_host}\" --off --db \"{sb10['tmp']}/btstack.tlv\" "
            f"--state \"{sb10['tmp']}/bt-devices.conf\" --radio-conf \"{sb10['tmp']}/radio.conf\" "
            f"--bluedroid-conf /nonexistent \"$@\"\n"
        )
        os.chmod(f"{sb10['dir']}/bin/cyberslate-powerd", 0o755)
        os.chmod(f"{sb10['dir']}/bin/cyberslate-netd", 0o755)
        os.chmod(f"{sb10['dir']}/bin/cyberslate-btd", 0o755)
        p4_psock = f"{sb10['tmp']}/powerd.sock"
        p4_nsock = f"{sb10['tmp']}/netd.sock"
        p4_bsock = f"{sb10['tmp']}/btd.sock"
        p4_bpcm = f"{sb10['tmp']}/a2dp.pcm"
        p4_bat = f"{sb10['tmp']}/bat"
        os.makedirs(p4_bat, exist_ok=True)
        open(f"{sb10['tmp']}/fl", "w").write("0\n")
        open(f"{p4_bat}/capacity", "w").write("80\n")
        open(f"{p4_bat}/voltage_now", "w").write("3900000\n")
        open(f"{p4_bat}/status", "w").write("Discharging\n")
        open(f"{sb10['tmp']}/ac", "w").write("0\n")
        open(f"{sb10['tmp']}/wmt", "w").write("0\n")
        sb10["env"].update({
            "CYBERSLATE_POWERD_PID": f"{sb10['tmp']}/powerd.pid",
            "CYBERSLATE_POWERD_SOCK": p4_psock,
            "CYBERSLATE_POWERD_LOG": f"{sb10['tmp']}/powerd.log",
            "CYBERSLATE_POWERD_FL_SYSFS": f"{sb10['tmp']}/fl",
            "CYBERSLATE_POWERD_BAT_DIR": p4_bat,
            "CYBERSLATE_POWERD_AC_ONLINE": f"{sb10['tmp']}/ac",
            "CYBERSLATE_POWERD_PWRKEY": "/dev/null",
            "CYBERSLATE_POWERD_NO_NETLINK": "1",
            "CYBERSLATE_NETD_PID": f"{sb10['tmp']}/netd.pid",
            "CYBERSLATE_NETD_SOCK": p4_nsock,
            "CYBERSLATE_NETD_LOG": f"{sb10['tmp']}/netd.log",
            "CYBERSLATE_NETD_WPA_CONF": f"{sb10['tmp']}/wpa.conf",
            "CYBERSLATE_NETD_WPA_CTRL_DIR": f"{sb10['tmp']}/wpactrl",
            "CYBERSLATE_NETD_WMT_DEV": f"{sb10['tmp']}/wmt",
            "CYBERSLATE_NETD_WPA_BIN": "none",
            "CYBERSLATE_NETD_DHCP_CMD": "none",
            "CYBERSLATE_NETD_FLUSH_CMD": "true",
            "CYBERSLATE_NETD_INIT_OFF": "1",
            "CYBERSLATE_BTD_PID": f"{sb10['tmp']}/btd.pid",
            "CYBERSLATE_BTD_SOCK": p4_bsock,
            "CYBERSLATE_BTD_PCM": p4_bpcm,
            "CYBERSLATE_BTD_DEV": "/dev/null",
            "CYBERSLATE_BTD_LOG": f"{sb10['tmp']}/btd.log",
        })
        try:
            run_our(sb10, "boot", "lab126_gui", check_rc=True)
            p4_ok = wait_for(
                lambda: os.path.exists(p4_psock) and os.path.exists(p4_nsock) and os.path.exists(p4_bsock)
                and "initctl stop dynconfig" in events_text(sb10),
                timeout=12.0,
            )
            ev10 = events_text(sb10)
            acs_i = ev10.find("initctl stop acsbtfd")
            pd_i = ev10.find("initctl stop powerd")
            check("8a. Pure-Linux launch stops Amazon BT/audio stack (acsbtfd before powerd), shows Startup splash, starts cyberslate-btd",
                  p4_ok and os.path.exists(p4_bsock) and os.path.exists(p4_bpcm)
                  and acs_i >= 0 and pd_i > acs_i
                  and "mock-cyberslate splash Startup…" in ev10
                  and "initctl stop btmanagerd" in ev10
                  and "initctl stop audiomgrd" in ev10 and "initctl stop broadcastd" in ev10, ev10)
            clear_events(sb10)
            run_our(sb10, "kindle", check_rc=True)
            ev10k = events_text(sb10)
            check("8b. kindle shows Shutdown splash, stops cyberslate-btd, and restores stock BT/audio stack",
                  not os.path.exists(p4_bsock) and not os.path.exists(p4_bpcm)
                  and "mock-cyberslate splash Shutdown…" in ev10k
                  and "initctl start btmanagerd" in ev10k and "initctl start acsbtfd" in ev10k
                  and "initctl start audiomgrd" in ev10k and "initctl start broadcastd" in ev10k, ev10k)
            # 8c. reclaim stops legacy HFP directly (never calling btstack.sh stop), stops acsbtfd before powerd, and shows splash
            clear_events(sb10)
            write_exec(f"{sb10['dir']}/btstack.sh", f"#!/bin/sh\necho \"btstack.sh $*\" >> \"{sb10['events']}\"\nexit 0\n")
            fake_hfp = subprocess.Popen(["/bin/sleep", "30"])
            open(sb10["env"]["CYBERSLATE_HFP_PID"], "w").write(f"{fake_hfp.pid}\n")
            run_our(sb10, "reclaim", check_rc=True)
            try:
                fake_hfp.wait(timeout=2)
            except Exception:
                fake_hfp.kill()
            ev10r = events_text(sb10)
            r_acs = ev10r.find("initctl stop acsbtfd")
            r_pd = ev10r.find("initctl stop powerd")
            check("8c. reclaim shows Startup splash, stops legacy HFP directly (no btstack.sh stop), stops acsbtfd before powerd",
                  os.path.exists(p4_bsock)
                  and "mock-cyberslate splash Startup…" in ev10r
                  and "btstack.sh" not in ev10r
                  and fake_hfp.poll() is not None
                  and os.path.exists(sb10["env"]["CYBERSLATE_HFP_STOPPING"])
                  and r_acs >= 0 and r_pd > r_acs, ev10r)
            # 8d. poweroff / reboot show Shutdown… splash, stop CyberSlate daemons, and exec poweroff / reboot
            clear_events(sb10)
            run_our(sb10, "poweroff", check_rc=True)
            ev10po = events_text(sb10)
            check("8d. poweroff shows Shutdown splash, stops cyberslate daemons, and runs poweroff",
                  "mock-cyberslate splash Shutdown…" in ev10po
                  and "mock-poweroff" in ev10po
                  and not os.path.exists(p4_bsock) and not os.path.exists(p4_nsock) and not os.path.exists(p4_psock),
                  ev10po)
            clear_events(sb10)
            run_our(sb10, "reboot", check_rc=True)
            ev10rb = events_text(sb10)
            check("8e. reboot shows Shutdown splash and runs reboot",
                  "mock-cyberslate splash Shutdown…" in ev10rb and "mock-reboot" in ev10rb,
                  ev10rb)
            # 8f. fallback never invokes rossini splash (safety contract: must not depend on rossini binary)
            clear_events(sb10)
            run_our(sb10, "fallback", "test", check_rc=True)
            check("8f. fallback restores stock stack without invoking cyberslate splash",
                  "mock-cyberslate splash" not in events_text(sb10) and "initctl start lab126_gui" in events_text(sb10),
                  events_text(sb10))
        finally:
            try: run_our(sb10, "kindle")
            except Exception: pass
            kill_sandbox_bg(sb10)

    # ---- 9. Direct reclaim from launch.sh (no X11 double-flash) + lock dedupe + real cyberslate-host splash PNG ----
    sb11 = make_sandbox(f"{td}/sb-direct-reclaim")
    shutil.copy2(f"{root}/device/launch.sh", f"{sb11['dir']}/launch.sh")
    os.chmod(f"{sb11['dir']}/launch.sh", 0o755)
    os.makedirs(f"{sb11['home']}/config", exist_ok=True)
    open(f"{sb11['home']}/config/startup.conf", "w").write("start=only\n")
    open(sb11["env"]["CYBERSLATE_KINDLE_CHOSEN"], "w").write("")
    # Replace startup.sh with a fast recorder that also holds RECLAIM_LOCK briefly
    write_exec(f"{sb11['dir']}/startup.sh", f"""#!/bin/sh
echo "direct-startup $*" >> "{sb11['events']}"
mkdir -p "{sb11['env']['CYBERSLATE_RECLAIM_LOCK']}"
echo $$ > "{sb11['env']['CYBERSLATE_RECLAIM_LOCK']}/pid"
sleep 1
rm -rf "{sb11['env']['CYBERSLATE_RECLAIM_LOCK']}"
exit 0
""")
    r_dir = subprocess.run(["/bin/sh", f"{sb11['dir']}/launch.sh", "apps", "checked"], env=sb11["env"], capture_output=True, text=True)
    got_dir = wait_for(lambda: "direct-startup reclaim" in events_text(sb11), timeout=3.0)
    # While RECLAIM_LOCK is held, `launch.sh where` reports `ours` and a second swipe does not double-trigger
    r_where = subprocess.run(["/bin/sh", f"{sb11['dir']}/launch.sh", "where"], env=sb11["env"], capture_output=True, text=True)
    subprocess.run(["/bin/sh", f"{sb11['dir']}/launch.sh", "apps", "checked"], env=sb11["env"], capture_output=True, text=True)
    time.sleep(1.3)
    ev11 = events_text(sb11)
    check("9a. launch.sh triggers direct reclaim on swipe-up without starting X11 rossini apps, and dedupes while busy",
          r_dir.returncode == 0 and got_dir and ev11.count("direct-startup reclaim") == 1
          and "mock-cyberslate apps" not in ev11 and r_where.stdout.strip() == "ours",
          f"rc={r_dir.returncode} where={r_where.stdout!r} ev={ev11!r}")

    sp1 = f"{td}/splash-startup.png"
    sp2 = f"{td}/splash-shutdown.png"
    senv = dict(os.environ)
    senv["CYBERSLATE_DIR"] = f"{root}/device"
    senv["CYBERSLATE_HOME"] = td
    rs1 = subprocess.run([
        host, "splash", "Startup…",
        "--line", ".. Stopping stock UI (lab126_gui)...",
        "--line", "OK Stopped stock UI & framework",
        "--line", "OK Started cyberslate-powerd (light=0)",
        "--line", "OK Started cyberslate-netd (wlan0)",
        "--line", "OK Started cyberslate-btd (/dev/stpbt)",
        "--png", sp1,
    ], env=senv, capture_output=True, text=True)
    rs2 = subprocess.run([
        host, "splash", "Shutdown…",
        "--line", "OK Stopped cyberslate-powerd & guard",
        "--line", "OK Synced filesystems",
        "--line", "OK Powering off (hold power button to start)",
        "--png", sp2,
    ], env=senv, capture_output=True, text=True)
    # Also test live --fifo streaming + QUIT exit in real cyberslate-host
    fifo_p = f"{td}/test-splash.fifo"
    fp = subprocess.Popen([host, "splash", "Startup…", "--fifo", fifo_p, "--timeout", "10"], env=senv, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    fifo_up = wait_for(lambda: os.path.exists(fifo_p) and stat.S_ISFIFO(os.stat(fifo_p).st_mode), timeout=4.0)
    if fifo_up:
        with open(fifo_p, "w") as fw:
            fw.write(".. Stopping stock UI...\nOK Started cyberslate-powerd\nQUIT\n")
    try:
        fp.wait(timeout=4.0)
    except Exception:
        fp.kill()
    check("9b. cyberslate-host splash renders both boot-console PNGs and streams --fifo cleanly to QUIT",
          rs1.returncode == 0 and rs2.returncode == 0
          and os.path.exists(sp1) and os.path.getsize(sp1) > 2000
          and os.path.exists(sp2) and os.path.getsize(sp2) > 2000
          and fifo_up and fp.returncode == 0 and not os.path.exists(fifo_p),
          f"rc1={rs1.returncode} rc2={rs2.returncode} fifo_up={fifo_up} fp_rc={fp.returncode}")

    # ---- 10. Power menu Restart & Turn off route through startup.sh in CyberSlate-only mode ----
    sb12 = make_sandbox(f"{td}/sb-powermenu")
    open(sb12["env"]["CYBERSLATE_STARTUP_ARMED"], "w").write("")
    write_exec(f"{sb12['dir']}/startup.sh", f'#!/bin/sh\necho "power-startup $*" >> "{sb12["events"]}"\nexit 0\n')
    for action, tap_xy, expected in (("reboot", (246, 677), "power-startup reboot"),
                                     ("poweroff", (246, 777), "power-startup poweroff")):
        clear_events(sb12)
        pm_env = {
            "CYBERSLATE_STARTUP_SH": f"{sb12['dir']}/startup.sh",
            "CYBERSLATE_STARTUP_ARMED": sb12["env"]["CYBERSLATE_STARTUP_ARMED"],
            "CYBERSLATE_KINDLE_CHOSEN": sb12["env"]["CYBERSLATE_KINDLE_CHOSEN"],
            "CYBERSLATE_IDLE_SLEEP_S": "600",
        }
        sp = drive.Slate("apps", host=host, env=pm_env)
        sp._line("powerkey 1 0 0 0"); time.sleep(0.6)
        sp.tap(104, 912); time.sleep(0.4)       # ⏻ popover
        sp.tap(*tap_xy); time.sleep(0.3)        # arm
        sp.tap(*tap_xy)                         # confirm -> after_exit -> startup.sh reboot|poweroff
        got_p = wait_for(lambda: expected in events_text(sb12), timeout=4.0)
        sp.close()
        check(f"10. Power menu {action} in CyberSlate-only mode invokes startup.sh {action}",
              got_p, events_text(sb12))

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
