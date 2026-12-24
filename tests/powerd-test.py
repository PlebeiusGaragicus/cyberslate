#!/usr/bin/env python3
"""
tests/powerd-test.py — comprehensive unit & integration tests for cyberslate-powerd
(src/daemons/cyberslate_powerd.c) against mock sysfs, evdev, uevent, RTC,
frontlight, and /sys/power/state fixtures on the host.

Usage: python3 -I tests/powerd-test.py [BUILD_DIR/cyberslate-host]
"""
import os, select, shutil, socket, struct, subprocess, sys, tempfile, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from powerd_fixture import ROOT, POWERD, EV_KEY, KEY_POWER, Powerd as MockPowerd, check, ok, wfile, rfile, pack_key, release_suspend

# ---- Run all tests ----
d = MockPowerd()
try:
    # 1. Socket & initial status + --cmd client mode
    check("1a. ping responds pong", d.cmd("ping") == "ok pong")
    st = d.cmd("status")
    check("1b. initial status reports active, level 12 (raw 170), battery 85% 3920mV, cover open",
          "state=active" in st and "light=12 raw=170 max=24" in st
          and "bat=85 mv=3920 ma=-45 chg=0 status=Discharging cover=open" in st, st)
    cli_env = dict(os.environ, CYBERSLATE_POWERD_SOCK=d.sock_path)
    r_st = subprocess.run([POWERD, "--cmd", "state"], env=cli_env, capture_output=True, text=True)
    r_lg = subprocess.run([POWERD, "--cmd", "light", "get"], env=cli_env, capture_output=True, text=True)
    check("1c. --cmd CLI returns state and light get over UNIX socket",
          r_st.returncode == 0 and r_st.stdout.strip() == "active"
          and r_lg.returncode == 0 and r_lg.stdout.strip() == "ok 12 24 170",
          f"st=({r_st.returncode},{r_st.stdout!r}) lg=({r_lg.returncode},{r_lg.stdout!r})")

    # 2. Frontlight 25-entry Rossini LUT + clamping
    lut_ok = True
    for lv, raw in ((0, 0), (1, 7), (6, 37), (12, 170), (24, 2047)):
        d.cmd(f"light set {lv}")
        if rfile(d.fl_file) != str(raw):
            lut_ok = False
    d.cmd("light set -5")
    lut_ok = lut_ok and rfile(d.fl_file) == "0"
    d.cmd("light set 99")
    lut_ok = lut_ok and rfile(d.fl_file) == "2047"
    check("2. Frontlight writes exact 25-level Rossini LUT (0..24 -> 0..2047) with clamping", lut_ok, rfile(d.fl_file))

    # 3. Smooth non-blocking fade + mid-fade override
    d.cmd("light set 12")
    d.cmd("light fade 2 250")
    time.sleep(0.11)
    mid = int(rfile(d.fl_file) or "-1")
    time.sleep(0.25)
    end_raw = int(rfile(d.fl_file) or "-1")
    check("3. Smooth non-blocking frontlight fade ramps intermediate values and lands at target (level 2 = 10)",
          10 < mid < 170 and end_raw == 10, f"mid={mid} end={end_raw}")

    # 4a. Evdev powerkey short press -> sleep (light 0, sleep hook) -> short press -> wake (restores light)
    d.cmd("light set 15")  # raw 302
    d.cmd("hold testblock")  # prevent instant suspend during short-press wake test
    e0 = len(d.events)
    d.send_key(1); time.sleep(0.05); d.send_key(0)
    ev_slp = d.wait_event("sleep", start=e0)
    time.sleep(0.15)
    raw_asleep = rfile(d.fl_file)
    hooks = rfile(d.hooks_log)
    check("4a. Evdev short power press sleeps, turns frontlight off, and runs sleep hook",
          ev_slp == "sleep powerkey" and raw_asleep == "0" and "sleep-hook" in hooks,
          f"ev={ev_slp} raw={raw_asleep} hooks={hooks!r}")

    # 4b. Light set while asleep is deferred until wake
    d.cmd("light set 8")  # raw 72
    raw_still_off = rfile(d.fl_file)
    e1 = len(d.events)
    d.send_key(1); time.sleep(0.05); d.send_key(0)
    ev_wk = d.wait_event("wake", start=e1)
    raw_woke = rfile(d.fl_file)
    check("4b. Light change while asleep stays off until wake, then applies level 8 (raw 72)",
          raw_still_off == "0" and ev_wk == "wake powerkey" and raw_woke == "72",
          f"asleep={raw_still_off} ev={ev_wk} woke={raw_woke}")

    # 4c. Mid-fade sleep saves target level (20 -> 840) and restores it on wake
    d.cmd("light fade 20 800")
    time.sleep(0.08)
    d.cmd("sleep")
    off_mid = rfile(d.fl_file)
    d.cmd("wake")
    restored = rfile(d.fl_file)
    check("4c. Sleep mid-fade cuts light immediately and wake restores fade target (level 20 = 840)",
          off_mid == "0" and restored == "840", f"off={off_mid} restored={restored}")

    # 4d. Evdev power button hold (>= hold_ms) emits powerhold without double-firing powerkey
    e2 = len(d.events)
    d.send_key(1)
    ev_hld = d.wait_event("powerhold", secs=1.5, start=e2)
    d.send_key(0)
    d.drain_events(0.15)
    pk_after = [e for e in d.events[e2:] if e == "powerkey"]
    check("4d. Evdev power hold emits powerhold while held; on release powerup, and no short powerkey",
          ev_hld == "powerhold" and not pk_after and "powerup" in d.events[e2:], f"ev={ev_hld} after={d.events[e2:]}")

    # 4e. a shell listening: a short press while awake is told and decides nothing; the shell gone, it sleeps again
    sh4 = d._connect()
    assert d.cmd_on(sh4, "subscribe shell") == "ok subscribed"
    e3 = len(d.events)
    d.send_key(1); time.sleep(0.05); d.send_key(0)
    ev_pk = d.wait_event("powerkey", start=e3)
    d.drain_events(0.15)
    st_held = d.cmd("status")
    check("4e. with a shell listening a short press is told to it and the daemon does not sleep by itself",
          ev_pk == "powerkey" and "state=active" in st_held, f"ev={ev_pk} st={st_held}")
    sh4.close()
    time.sleep(0.2)

    # 5. BD71828 PMIC uevents (short = ACTION=online, mid = ACTION=offline) + deduplication
    e4 = len(d.events)
    d.send_uevent("ACTION=online DEVPATH=/devices/platform/10019000.i2c/i2c-1/1-004b SUBSYSTEM=i2c DRIVER=rohm-bd71828")
    d.send_key(1); d.send_key(0)  # simultaneous synthetic evdev pulse must be deduplicated!
    ev_s1 = d.wait_event("sleep", start=e4)
    d.drain_events(0.2)
    pk_cnt = sum(1 for e in d.events[e4:] if e == "powerkey")
    d.cmd("wake")
    e5 = len(d.events)
    d.send_uevent("ACTION=offline DEVPATH=/devices/platform/10019000.i2c/i2c-1/1-004b SUBSYSTEM=i2c DRIVER=rohm-bd71828")
    ev_mid = d.wait_event("powerhold", start=e5)
    check("5. BD71828 PMIC uevents handle short (online, deduplicated) and mid hold (offline)",
          ev_s1 == "sleep powerkey" and pk_cnt == 1 and ev_mid == "powerhold",
          f"slp={ev_s1} pk_cnt={pk_cnt} mid={ev_mid}")

    # 6. Hall cover sensor + cover=off config
    e6 = len(d.events)
    wfile(d.hall_file, "1\n")
    d.send_uevent("HALLSENSOR=closed")
    ev_c1 = d.wait_event("sleep", start=e6)
    e7 = len(d.events)
    wfile(d.hall_file, "0\n")
    d.send_uevent("HALLSENSOR=opened")
    ev_c2 = d.wait_event("wake", start=e7)
    wfile(d.cover_conf, "cover=off\n")
    e8 = len(d.events)
    wfile(d.hall_file, "1\n")
    d.send_uevent("HALLSENSOR=closed")
    ev_c3 = d.wait_event("cover", start=e8)
    d.drain_events(0.15)
    st_covoff = d.cmd("status")
    wfile(d.cover_conf, "cover=on\n")
    wfile(d.hall_file, "0\n")
    d.send_uevent("HALLSENSOR=opened")
    d.drain_events(0.1)
    check("6. Hall cover sleeps/wakes when cover=on and ignores sleep when cover=off",
          ev_c1 == "sleep cover" and ev_c2 == "wake cover" and ev_c3 == "cover closed" and "state=active" in st_covoff,
          f"c1={ev_c1} c2={ev_c2} c3={ev_c3} st={st_covoff}")

    # 7a. Holds block suspend; connection-scoped hold auto-releases on disconnect; RTC wakealarm + mem suspend
    d.cmd("unhold testblock")
    hconn = d._connect()
    assert d.cmd_on(hconn, "hold-conn audio") == "ok held"
    if os.path.exists(d.state_file):
        os.unlink(d.state_file)
    d.cmd("sleep")
    time.sleep(0.4)
    blocked = not os.path.exists(d.state_file) and "state=screenSaver" in d.cmd("status")

    rtc_target = int(time.time()) + 300
    d.cmd(f"rtc {rtc_target}")
    e9 = len(d.events)
    hconn.close()  # auto-releases hold-conn audio -> suspend proceeds!
    ev_susp = d.wait_event("suspending", secs=2.5, start=e9)
    time.sleep(0.15)
    st_mem = rfile(d.state_file)
    alm = rfile(os.path.join(d.rtc_dir, "wakealarm"))
    check("7a. Connection hold blocks suspend, auto-releases on disconnect, emits suspending mem, arms RTC wakealarm, and writes mem",
          blocked and ev_susp == "suspending mem" and st_mem == "mem" and alm == str(rtc_target),
          f"blocked={blocked} susp={ev_susp} mem={st_mem!r} alm={alm!r}")

    # 7a2. Asleep, the power button alone wakes it. The stand-in's suspend returns at once, as a resume by something
    #      that is no alarm, charger or cover does (the screen touched, the slate lifted): no press follows, so the
    #      slate suspends again, and again; nobody is told and nothing is lit
    time.sleep(1.1)   # (two of the waits for a press)
    d.drain_events(0.1)
    evs_q = d.events[e9:]
    st_q = d.cmd("status")
    check("7a2. A resume that no press of the power button follows is no wake: asleep again, nobody told, the light off",
          not any(e.startswith(("resumed", "wake", "powerkey")) for e in evs_q) and evs_q.count("suspending mem") == 1
          and "state=active" not in st_q and "state=standby" not in st_q and rfile(d.fl_file) == "0"
          and "asleep again (2 in a row)" in rfile(d.stderr_log), f"evs={evs_q} st={st_q}")

    # 7a3. … and the press that follows a resume is the wake, at the press itself; its release is nothing more
    e9b = len(d.events)
    d.send_key(1)
    ev_wk2 = d.wait_event("wake", secs=2.5, start=e9b)
    d.send_key(0)
    time.sleep(0.3)
    d.drain_events(0.1)
    evs_p = d.events[e9b:]
    check("7a3. The press after a resume wakes it: told as the button, the suspend's length and the wake, and its release is nothing",
          ev_wk2 == "wake powerkey" and evs_p.count("powerkey") == 1 and any(e.startswith("resumed ") for e in evs_p)
          and not any(e.startswith(("sleep", "powerup", "powerhold")) for e in evs_p) and "state=active" in d.cmd("status"),
          f"evs={evs_p} st={d.cmd('status')}")
    time.sleep(0.5)   # (past the waking press's window: the button is a button again)

    # 7a4. the press itself gone by while the slate was suspended: its release, read first, is the wake
    d.drain_events(0.1)
    e9c = len(d.events)
    d.cmd("sleep")
    d.wait_event("suspending", secs=2.5, start=e9c)
    time.sleep(0.2)
    d.send_key(0)
    ev_wk3 = d.wait_event("wake", secs=2.5, start=e9c)
    time.sleep(0.5)
    d.drain_events(0.1)
    check("7a4. A release with no press before it, after a resume, wakes too",
          ev_wk3 == "wake powerkey" and d.events[e9c:].count("powerkey") == 1 and "state=active" in d.cmd("status"),
          f"evs={d.events[e9c:]}")

    # 7b. RTC alarm wake stays in screenSaver (does not wake screen / frontlight stays 0)
    d.cmd("light set 12")
    if os.path.exists(d.state_file):
        os.unlink(d.state_file)
    os.mkfifo(d.state_file)   # a suspend that lasts until release_suspend
    d.cmd("rtc +2")
    e10 = len(d.events)
    d.cmd("sleep")
    d.wait_event("suspending", secs=2.5, start=e10)
    time.sleep(2.2)   # the alarm's second passes
    mem_b = release_suspend(d)
    ev_rtc = d.wait_event("rtc_wake", secs=2.5, start=e10)
    d.cmd("hold testblock")   # (no second suspend while we look)
    st_rtc = d.cmd("status")
    fl_rtc = rfile(d.fl_file)
    d.cmd("wake")
    d.cmd("unhold testblock")
    os.unlink(d.state_file)
    check("7b. RTC alarm resume emits rtc_wake and stays in screenSaver with frontlight off",
          mem_b == "mem" and ev_rtc == "rtc_wake" and "state=screenSaver" in st_rtc and fl_rtc == "0",
          f"mem={mem_b!r} ev={ev_rtc} st={st_rtc} fl={fl_rtc}")

    # 7b2. A wake target already past is dropped (not told as an alarm), and none outlives a wake; the press that
    #      woke it after a resume is neither a sleep nor told twice
    d.cmd("rtc 1000")
    d.drain_events(0.1)
    e10b = len(d.events)
    d.cmd("sleep")
    d.wait_event("suspending", secs=2.5, start=e10b)
    time.sleep(0.2)
    d.send_key(1); time.sleep(0.03); d.send_key(0)
    ev_wk_stale = d.wait_event("wake", secs=2.5, start=e10b)
    time.sleep(0.3)
    d.drain_events(0.1)
    evs_stale = d.events[e10b:]
    st_stale = d.cmd("status")
    check("7b2. A past wake target is dropped, a wake forgets the target, and the waking press does nothing more",
          ev_wk_stale == "wake powerkey" and "rtc_wake" not in evs_stale and evs_stale.count("powerkey") == 1
          and "sleep powerkey" not in evs_stale and "state=active" in st_stale and "rtc=0" in st_stale
          and "s past: dropped" in rfile(d.stderr_log), f"evs={evs_stale} st={st_stale}")
    time.sleep(0.5)   # (past the waking press's window: the button is a button again)

    # 7b2a. Told by the power chip too: after the press that woke it (the key's own event), the chip's word of the
    #       same press is no second press
    d.drain_events(0.1)
    e10c = len(d.events)
    d.cmd("sleep")
    d.wait_event("suspending", secs=2.5, start=e10c)
    time.sleep(0.2)
    d.send_key(1)
    ev_wk_two = d.wait_event("wake", secs=2.5, start=e10c)
    d.send_uevent("ACTION=offline DEVPATH=/devices/platform/10019000.i2c/i2c-1/1-004b SUBSYSTEM=i2c DRIVER=rohm-bd71828")   # (held)
    time.sleep(0.15)
    d.send_key(0)
    d.send_uevent("ACTION=online DEVPATH=/devices/platform/10019000.i2c/i2c-1/1-004b SUBSYSTEM=i2c DRIVER=rohm-bd71828")    # (let go)
    time.sleep(0.3)
    d.drain_events(0.1)
    evs_two = d.events[e10c:]
    check("7b2a. The waking press told again by the power chip, as a hold and as a press, is nothing more",
          ev_wk_two == "wake powerkey" and evs_two.count("powerkey") == 1 and "powerhold" not in evs_two
          and evs_two.count("sleep cmd") == 1 and "sleep powerkey" not in evs_two and "state=active" in d.cmd("status"), f"evs={evs_two} st={d.cmd('status')}")
    time.sleep(0.5)

    # 7b3-5. The battery watch: with no client wake asked, a suspend on the battery still arms the RTC; that wake tells
    #        nobody, reads the gauge twice (a critical battery shuts down) and suspends again; a press meanwhile wakes
    dw = MockPowerd(extra_env={"CYBERSLATE_POWERD_BATT_WATCH_S": "1"})
    try:
        os.mkfifo(dw.state_file)
        alarm = os.path.join(dw.rtc_dir, "wakealarm")
        ew = len(dw.events)
        dw.cmd("sleep")
        dw.wait_event("suspending", secs=2.5, start=ew)
        time.sleep(0.2)
        alm1 = int(rfile(alarm) or 0)
        time.sleep(1.2)
        release_suspend(dw)
        time.sleep(1.1)   # one more reading (poll + 0.5 s), then asleep again with a new alarm
        dw.drain_events(0.1)
        evs_w = dw.events[ew:]
        alm2 = int(rfile(alarm) or 0)
        check("7b3. The battery watch arms the RTC with no client wake, tells nobody at its wake and suspends again",
              alm1 > 0 and alm2 > alm1 and evs_w.count("suspending mem") == 1
              and not any(e.startswith(("resumed", "wake", "rtc_wake")) for e in evs_w)
              and "battery watch" in rfile(dw.stderr_log), f"alm1={alm1} alm2={alm2} evs={evs_w}")

        ew2 = len(dw.events)
        time.sleep(0.3)
        release_suspend(dw)   # (its alarm's second has passed)
        time.sleep(0.15)
        dw.send_key(1); time.sleep(0.03); dw.send_key(0)
        ev_wk_w = dw.wait_event("wake", secs=2.0, start=ew2)
        check("7b4. A power press during the battery watch's look wakes", ev_wk_w == "wake powerkey", f"ev={ev_wk_w} evs={dw.events[ew2:]}")

        ew3 = len(dw.events)
        dw.cmd("sleep")
        dw.wait_event("suspending", secs=2.5, start=ew3)
        wfile(os.path.join(dw.bat_dir, "capacity"), "1\n")   # runs down while suspended
        time.sleep(1.4)
        release_suspend(dw)
        ev_crit_w = dw.wait_event("critbatt", secs=2.5, start=ew3)
        time.sleep(0.2)
        keep = os.open(dw.state_file, os.O_RDONLY | os.O_NONBLOCK)   # (later writes return at once: the daemon can quit)
        check("7b5. A battery found critical by the watch's two readings shuts down",
              ev_crit_w is not None and ev_crit_w.startswith("critbatt 1") and "poweroff" in rfile(dw.hooks_log),
              f"ev={ev_crit_w} hooks={rfile(dw.hooks_log)!r}")
    finally:
        dw.close()
        try:
            os.close(keep)
        except (NameError, OSError):
            pass

    # 7b6-9. The kernel's two kinds of suspend, what resumed it, and a press whose event is lost
    ktmp = tempfile.mkdtemp(prefix="powerd-deep-")
    ext, irqf, tab = (os.path.join(ktmp, n) for n in ("state-extended", "pm_wakeup_irq", "interrupts"))
    wfile(ext, "1\n"); wfile(irqf, "48\n")   # (left set by a daemon that went in the middle of a sleep)
    wfile(tab, "           CPU0       CPU1\n 45:         53          0   mt-eint  17 Edge      kx122\n"
               " 48:        713          0   mt-eint  20 Edge      elan_ktf\n 90:        601          0   mt-eint  62 Level     bd71828_irq\n")
    blog = os.path.join(ktmp, "battery.tsv")
    dk = MockPowerd(extra_env={"CYBERSLATE_POWERD_STATE_EXT": ext, "CYBERSLATE_POWERD_WAKE_IRQ": irqf,
                               "CYBERSLATE_POWERD_INTERRUPTS": tab, "CYBERSLATE_POWERD_BATT_WATCH_S": "0",
                               "CYBERSLATE_POWERD_BATTLOG": blog, "CYBERSLATE_POWERD_BATTLOG_S": "100000"})
    try:
        os.mkfifo(dk.state_file)
        ek = len(dk.events)
        awake_ext = rfile(ext)
        dk.cmd("sleep")
        dk.wait_event("suspending", secs=2.5, start=ek)
        time.sleep(0.2)
        deep = rfile(ext)
        release_suspend(dk)   # (the screen touched: interrupt 48)
        time.sleep(0.15)
        mid = rfile(ext)
        time.sleep(0.6)       # (no press: suspended again)
        deep2 = rfile(ext)
        check("7b6. Every suspend is the kernel's sleep (state-extended 1), a nap (0) while it runs; the screen's interrupt is no wake and is named in the log",
              awake_ext == "0" and deep == "1" and mid == "0" and deep2 == "1" and
              "(interrupt 48 elan_ktf)" in rfile(dk.stderr_log) and not any(e.startswith(("wake", "resumed")) for e in dk.events[ek:]),
              f"ext={awake_ext},{deep},{mid},{deep2} evs={dk.events[ek:]}")

        wfile(irqf, "90\n")
        release_suspend(dk)   # (the power chip, and no press read)
        time.sleep(0.7)
        dk.drain_events(0.1)
        once = rfile(ext) == "1" and not any(e.startswith("wake") for e in dk.events[ek:])
        release_suspend(dk)   # (… and again, seconds later)
        ev_again = dk.wait_event("wake", secs=2.0, start=ek)
        check("7b7. Resumed by the power chip with no press read it sleeps on; resumed by it again within seconds, it wakes: a lost press cannot keep it asleep",
              once and ev_again == "wake powerkey" and "state=active" in dk.cmd("status") and rfile(ext) == "0"
              and "taken for the power button" in rfile(dk.stderr_log), f"once={once} ev={ev_again} evs={dk.events[ek:]}")

        # the cover, where it is switched on: opened while the slate was suspended, it is the wake
        ek2 = len(dk.events)
        wfile(dk.hall_file, "1\n"); dk.send_uevent("HALLSENSOR=closed")
        dk.wait_event("suspending", secs=2.5, start=ek2)
        time.sleep(0.2)
        wfile(dk.hall_file, "0\n"); wfile(irqf, "58\n")
        release_suspend(dk)
        ev_cov = dk.wait_event("wake", secs=2.0, start=ek2)
        check("7b8. The cover opened while it was suspended wakes it (the cover switched on)",
              ev_cov == "wake cover" and "cover opened" in dk.events[ek2:] and "state=active" in dk.cmd("status"), f"evs={dk.events[ek2:]}")

        # a press in the suspend's last moments, made while the daemon is busy with what it writes before a suspend
        # (here: the battery's log, a pipe nobody reads yet): read before the suspend is written, it is the wake
        wfile(dk.hall_file, "0\n"); dk.send_uevent("HALLSENSOR=opened"); time.sleep(0.2)
        ek3 = len(dk.events)
        os.unlink(dk.state_file)   # (a suspend that would return at once, were it written)
        if os.path.exists(blog): os.unlink(blog)
        os.mkfifo(blog)
        dk.cmd("sleep")
        dk.wait_event("readyToSuspend", secs=2.5, start=ek3)
        time.sleep(0.4)       # (the countdown is over: the daemon waits in the log's open)
        dk.send_key(1)
        rd = os.open(blog, os.O_RDONLY | os.O_NONBLOCK)   # (… and goes on)
        ev_late = dk.wait_event("wake", secs=2.5, start=ek3)
        dk.send_key(0)
        time.sleep(0.2)
        check("7b9. A press as the slate is about to suspend is the wake, and nothing is written to suspend it",
              ev_late == "wake powerkey" and not os.path.exists(dk.state_file) and "suspending mem" not in dk.events[ek3:]
              and rfile(ext) == "0", f"ev={ev_late} evs={dk.events[ek3:]} ext={rfile(ext)}")
        os.close(rd)

        # held in the countdown to a suspend, it steps back: the kernel is not left told of a sleep while it runs
        os.unlink(blog)
        os.mkfifo(dk.state_file)
        ek4 = len(dk.events)
        time.sleep(0.5)
        dk.cmd("sleep")
        dk.wait_event("readyToSuspend", secs=2.5, start=ek4)
        dk.cmd("hold look")
        time.sleep(0.5)
        held_ext, held_st = rfile(ext), dk.cmd("status")
        dk.cmd("unhold look")
        ev_s2 = dk.wait_event("suspending", secs=2.5, start=ek4)
        time.sleep(0.2)
        deep3 = rfile(ext)
        wfile(irqf, "48\n"); release_suspend(dk); time.sleep(0.15); dk.send_key(1); dk.wait_event("wake", secs=2.0, start=ek4); dk.send_key(0)
        check("7b10. A hold taken in the countdown: back to screenSaver with the kernel told of no sleep, and the sleep again once it goes",
              held_ext == "0" and "state=screenSaver" in held_st and ev_s2 == "suspending mem" and deep3 == "1"
              and "state=active" in dk.cmd("status"), f"ext={held_ext},{deep3} st={held_st} evs={dk.events[ek4:]}")
    finally:
        dk.close()
        shutil.rmtree(ktmp, ignore_errors=True)

    # 7b11. The shell's hold for the sleep face's fetch goes with the shell: one that dies in the middle of a fetch does
    #       not keep the slate from its suspend (and with it the radios on)
    dh = MockPowerd()
    try:
        os.mkfifo(dh.state_file)
        sh = dh._connect()
        assert dh.cmd_on(sh, "subscribe shell") == "ok subscribed"
        eh = len(dh.events)
        dh.cmd("sleep"); dh.cmd("sleep_ready"); dh.cmd("hold sleep-sync")
        time.sleep(0.9)   # (well past the delay and the grace)
        kept = not any(e.startswith(("readyToSuspend", "suspending")) for e in dh.events[eh:]) and "holds=1" in dh.cmd("status")
        sh.close()
        ev_h = dh.wait_event("suspending", secs=2.5, start=eh)
        check("7b11. The shell gone in the middle of the sleep face's fetch: its hold is dropped and the slate suspends",
              kept and ev_h == "suspending mem", f"kept={kept} evs={dh.events[eh:]}")
        release_suspend(dh)
        os.unlink(dh.state_file)
    finally:
        dh.close()

    # 7c-d. Dedicated low-poll daemon: CYBERSLATE_POWERD_INIT_LIGHT + charger plug during suspend stays in screenSaver
    dc = MockPowerd(extra_env={"CYBERSLATE_POWERD_POLL_MS": "30000", "CYBERSLATE_POWERD_INIT_LIGHT": "15"}, init_fl="0\n")
    try:
        st_il = dc.cmd("status")
        check("7c. CYBERSLATE_POWERD_INIT_LIGHT restores level 15 (raw 302) when initial raw brightness is 0",
              "light=15 raw=302" in st_il and rfile(dc.fl_file) == "302", f"st={st_il} fl={rfile(dc.fl_file)}")
        e_chg = len(dc.events)
        dc.cmd("sleep")
        dc.wait_event("readyToSuspend", secs=2.0, start=e_chg)
        wfile(dc.ac_file, "1\n")  # charger plugged during suspend (poll_ms=30s so only do_suspend sees it on resume)
        ev_cw = dc.wait_event("charger_wake", secs=2.5, start=e_chg)
        st_cw = dc.cmd("status")
        fl_cw = rfile(dc.fl_file)
        check("7d. Charger plug during suspend emits charger_wake and stays in screenSaver with light off",
              ev_cw == "charger_wake" and "state=screenSaver" in st_cw and fl_cw == "0",
              f"ev={ev_cw} st={st_cw} fl={fl_cw}")
    finally:
        dc.close()

    # 8a. Charger plug event + low battery while charging NEVER shuts down
    e11 = len(d.events)
    wfile(d.ac_file, "1\n")
    wfile(os.path.join(d.bat_dir, "status"), "Charging\n")
    wfile(os.path.join(d.bat_dir, "capacity"), "1\n")
    wfile(os.path.join(d.bat_dir, "voltage_now"), "3400000\n")
    d.send_uevent("SUBSYSTEM=power_supply ACTION=change")
    ev_chg = d.wait_event("charger", start=e11)
    time.sleep(0.45)  # multiple poll cycles at 1% / 3400 mV while charging
    check("8a. Charger plug notifies subscribers and 1%/3400mV while charging NEVER triggers shutdown",
          ev_chg == "charger 1" and "poweroff" not in rfile(d.hooks_log),
          f"ev={ev_chg} hooks={rfile(d.hooks_log)!r}")

    # 8b. Single transient dip when discharging does NOT shut down (requires 2 consecutive readings)
    wfile(os.path.join(d.bat_dir, "capacity"), "10\n")
    wfile(os.path.join(d.bat_dir, "voltage_now"), "3700000\n")
    wfile(d.ac_file, "0\n")
    wfile(os.path.join(d.bat_dir, "status"), "Discharging\n")
    d.cmd("poll")
    wfile(os.path.join(d.bat_dir, "voltage_now"), "3450000\n")  # <= 3460 mV once
    d.cmd("poll")
    wfile(os.path.join(d.bat_dir, "voltage_now"), "3700000\n")  # recovered before 2nd poll
    d.cmd("poll")
    check("8b. Single transient voltage dip below 3460 mV does not trigger shutdown",
          "poweroff" not in rfile(d.hooks_log), rfile(d.hooks_log))

    # 8c. Two consecutive critical discharging readings -> critbatt event, light 0, crit-hook BEFORE poweroff
    d.cmd("light set 12")
    e12 = len(d.events)
    wfile(os.path.join(d.bat_dir, "capacity"), "2\n")
    wfile(os.path.join(d.bat_dir, "voltage_now"), "3440000\n")
    ev_crit = d.wait_event("critbatt", secs=2.5, start=e12)
    time.sleep(0.2)
    hlines = rfile(d.hooks_log).splitlines()
    crit_idx = hlines.index("crit-hook") if "crit-hook" in hlines else -1
    po_idx = hlines.index("poweroff") if "poweroff" in hlines else -1
    check("8c. Two consecutive critical battery readings cut light, emit critbatt, run crit-hook then poweroff",
          ev_crit == "critbatt 2 3440" and rfile(d.fl_file) == "0" and 0 <= crit_idx < po_idx,
          f"ev={ev_crit} fl={rfile(d.fl_file)} hooks={hlines}")
finally:
    d.close()

# ---- 9. Live end-to-end integration: cyberslate-host (CYBERSLATE_EVDEV=1) <-> cyberslate-powerd-host ----
CYBERSLATE_HOST = sys.argv[1] if len(sys.argv) > 1 and os.path.basename(sys.argv[1]).startswith("cyberslate-host") else os.path.join(ROOT, ".build/cyberslate/cyberslate-host")
if os.path.exists(CYBERSLATE_HOST):
    sys.path.insert(0, os.path.join(ROOT, "tests"))
    import drive
    d2 = MockPowerd()
    d2.cmd("hold test-no-suspend")
    d2.cmd("light set 12")  # raw 170
    app_tmp = tempfile.mkdtemp(prefix="powerd-app-")
    try:
        home = os.path.join(app_tmp, "home")
        shutil.copytree(os.path.join(ROOT, "tools/shots-seed"), home)
        os.makedirs(os.path.join(home, "logs"), exist_ok=True)
        os.makedirs(os.path.join(home, "config"), exist_ok=True)
        run_dir = os.path.join(app_tmp, "run")
        os.makedirs(run_dir, exist_ok=True)
        wfile(os.path.join(home, "config/startup.conf"), "start=apps\ncover=on\n")
        touch_fifo = os.path.join(app_tmp, "touch.ev")
        os.mkfifo(touch_fifo)
        log = os.path.join(home, "logs/cyberslate.txt")
        env = dict(
            os.environ,
            CYBERSLATE_HOME=home,
            CYBERSLATE_DIR=drive.cs_dir(ROOT),
            CYBERSLATE_SECRETS=os.path.join(app_tmp, "sec"),
            CYBERSLATE_RUN_DIR=run_dir,
            CYBERSLATE_STORAGE_TEST="1",
            CYBERSLATE_LOG=log,
            CYBERSLATE_SCREEN="1680x1264@300",
            CYBERSLATE_EVDEV="1",
            CYBERSLATE_TOUCH=touch_fifo,
            CYBERSLATE_POWERD_SOCK=d2.sock_path,
        )
        ap = subprocess.Popen([CYBERSLATE_HOST, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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
            px, py = round(dx * 1680 / 1024.0), round(dy * 1264 / 758.0)   # (design units, landscape)
            EV_SYN, SYN_REPORT, EV_ABS = 0, 0, 3
            SLOT, X, Y, TID = 0x2F, 0x35, 0x36, 0x39
            evs = [(EV_ABS, SLOT, 0), (EV_ABS, TID, 77), (EV_ABS, X, px), (EV_ABS, Y, py), (EV_SYN, SYN_REPORT, 0)]
            os.write(tfd, b"".join(struct.pack("<IIHHi", 20, 0, t, c, v) for t, c, v in evs))
            time.sleep(0.06)
            evs2 = [(EV_ABS, SLOT, 0), (EV_ABS, TID, -1), (EV_SYN, SYN_REPORT, 0)]
            os.write(tfd, b"".join(struct.pack("<IIHHi", 20, 60000, t, c, v) for t, c, v in evs2))
            time.sleep(wait_s)

        ready = wait_log("loaded ", secs=5.0)
        time.sleep(1.2)
        check("9a. Live cyberslate-host is up and has told cyberslate-powerd what stays a standby (nothing)",
              ready and "standby: stayed by nothing" in logtext(), f"st={d2.cmd('status')} log={logtext()[-300:]}")

        # Open Control Center (the header's status pill) and tap Sun (full brightness: the right end of the light's row)
        ev_tap(923, 49, wait_s=0.7)
        ev_tap(390, 82, wait_s=0.6)   # (no warmth on this stand-in: the light's row is the card's middle)
        check("9b. Control Center Sun button writes max brightness level 24 (raw 2047) directly via cyberslate-powerd",
              rfile(d2.fl_file) == "2047", f"fl={rfile(d2.fl_file)} st={d2.cmd('status')}")
        ev_tap(512, 500, wait_s=0.5)  # close Control Center

        # A tap of the hardware power button: standby, and back (docs/device-contract.md; more in standby-test.py)
        n0 = len(logtext())
        d2.send_key(1); time.sleep(0.05); d2.send_key(0)
        in_sb = wait_log("power button: standby", secs=3.0, start=n0) and "state=standby" in d2.cmd("status")
        d2.send_key(1); time.sleep(0.05); d2.send_key(0)
        check("9c. Hardware KEY_POWER on cyberslate-powerd: cyberslate-host asks for standby, and a second press is awake",
              in_sb and wait_log("standby: awake again", secs=3.0, start=n0) and "state=active" in d2.cmd("status"),
              logtext()[n0:][-300:])

        # A sleep -> light 0, the shell told -> cover open wakes cyberslate-host & restores the light
        n1 = len(logtext())
        fl_was = rfile(d2.fl_file)
        d2.cmd("sleep")
        slept_ok = wait_log("power 1: sleeping", secs=3.5, start=n1) and "state=screenSaver" in d2.cmd("status") and rfile(d2.fl_file) == "0"
        wfile(d2.hall_file, "1\n"); d2.send_uevent("HALLSENSOR=closed"); time.sleep(0.1)
        wfile(d2.hall_file, "0\n"); d2.send_uevent("HALLSENSOR=opened")
        woke_ok = wait_log("power 0: awake", secs=3.0, start=n1) and "state=active" in d2.cmd("status") and rfile(d2.fl_file) == fl_was
        check("9d. cyberslate-powerd sleep (light 0) -> cover open wakes cyberslate-host & restores the light",
              slept_ok and woke_ok, f"slept={slept_ok} woke={woke_ok} st={d2.cmd('status')} fl={rfile(d2.fl_file)} was={fl_was}")

        os.close(tfd)
        ap.terminate()
        ap.wait(timeout=4.0)
    finally:
        d2.close()
        shutil.rmtree(app_tmp, ignore_errors=True)

# 10. Warmth (color temperature) sysfs control (Kobo lm3630a_led/color: 0=warmest .. 10=coolest)
warm_tmp = tempfile.mkdtemp(prefix="powerd-warm-")
try:
    wdir = os.path.join(warm_tmp, "lm3630a_led")
    wfile(os.path.join(wdir, "color"), "6\n")
    wfile(os.path.join(wdir, "max_color"), "10\n")
    dw = MockPowerd(extra_env={
        "CYBERSLATE_POWERD_WARM_SYSFS": os.path.join(wdir, "color"),
    })
    try:
        check("10a. warmth get reads inverted lm3630a_led/color (raw 6 -> level 4/10)",
              dw.cmd("warmth get") == "ok 4 10 0", dw.cmd("warmth get"))
        check("10b. warmth set 10 (warmest) writes raw 0",
              dw.cmd("warmth set 10") == "ok 10 10" and rfile(os.path.join(wdir, "color")) == "0",
              f"raw={rfile(os.path.join(wdir, 'color'))}")
        check("10c. warmth set 0 (coolest) writes raw 10",
              dw.cmd("warmth set 0") == "ok 0 10" and rfile(os.path.join(wdir, "color")) == "10",
              f"raw={rfile(os.path.join(wdir, 'color'))}")
    finally:
        dw.close()
finally:
    shutil.rmtree(warm_tmp, ignore_errors=True)

# 11. Kobo: perceptual 0..100 LUT, light.conf persistence (0 stays 0!),
#     gpio-keys deep-sleep wake gating, sleep_prepare/sleep_ready handshake, bezel LED, and battlog
k2_tmp = tempfile.mkdtemp(prefix="powerd-kobo-")
try:
    bl_dir = os.path.join(k2_tmp, "mxc_msp430.0")
    wdir = os.path.join(k2_tmp, "lm3630a_led")
    gpio_dir = os.path.join(k2_tmp, "gpio-keys")
    led_dir = os.path.join(k2_tmp, "led")
    lconf = os.path.join(k2_tmp, "light.conf")
    blog = os.path.join(k2_tmp, "battery.tsv")
    wfile(os.path.join(bl_dir, "brightness"), "0\n")
    wfile(os.path.join(bl_dir, "max_brightness"), "100\n")
    wfile(os.path.join(wdir, "color"), "0\n")
    wfile(os.path.join(wdir, "max_color"), "10\n")
    for fn in ("PageUp.deepslp_wake_en", "PageDown.deepslp_wake_en", "Hall.deepslp_wake_en"):
        wfile(os.path.join(gpio_dir, fn), "1\n")
    wfile(os.path.join(led_dir, "trigger"), "timer\n")
    wfile(os.path.join(led_dir, "brightness"), "1\n")

    dk = MockPowerd(extra_env={
        "CYBERSLATE_POWERD_FL_SYSFS": os.path.join(bl_dir, "brightness"),
        "CYBERSLATE_POWERD_WARM_SYSFS": os.path.join(wdir, "color"),
        "CYBERSLATE_POWERD_LIGHT_CONF": lconf,
        "CYBERSLATE_POWERD_INIT_LIGHT": "10",
        "CYBERSLATE_POWERD_INIT_WARMTH": "4",
        "CYBERSLATE_POWERD_GPIO_WAKE_DIR": gpio_dir,
        "CYBERSLATE_POWERD_LED_DIR": led_dir,
        "CYBERSLATE_POWERD_BATTLOG": blog,
        "CYBERSLATE_POWERD_BATTLOG_S": "5",
        "CYBERSLATE_POWERD_SLEEP_PREP_MS": "2000",
        "CYBERSLATE_RUN_DIR": os.path.join(k2_tmp, "run"),
    })
    try:
        # what the shell says of itself, in the run's own folder: the app in front; its pid, the last touch, what holds
        # it, Bluetooth connected, the Wi-Fi radio on, a player playing
        wfile(os.path.join(k2_tmp, "run", "front"), "podcasts\n")
        wfile(os.path.join(k2_tmp, "run", "awake"), f"{os.getpid()} {int(time.time())} S 2 1 1\n")
        # 11a. Kobo 0..100 perceptual LUT + startup LED off + gpio-keys wake gating (cover=on in MockPowerd!)
        dk.cmd("light set 1")
        r1 = rfile(os.path.join(bl_dir, "brightness"))
        dk.cmd("light set 12")
        r12 = rfile(os.path.join(bl_dir, "brightness"))
        dk.cmd("light set 24")
        r24 = rfile(os.path.join(bl_dir, "brightness"))
        check("11a. Kobo 0..100 perceptual LUT (1->1, 12->25, 24->100)",
              r1 == "1" and r12 == "25" and r24 == "100", f"r1={r1} r12={r12} r24={r24}")

        check("11b. Startup disables PageUp/PageDown deep-sleep wake, gates Hall by cover=on, turns off bezel LED",
              rfile(os.path.join(gpio_dir, "PageUp.deepslp_wake_en")) == "0"
              and rfile(os.path.join(gpio_dir, "PageDown.deepslp_wake_en")) == "0"
              and rfile(os.path.join(gpio_dir, "Hall.deepslp_wake_en")) == "1"
              and rfile(os.path.join(led_dir, "brightness")) == "0"
              and rfile(os.path.join(led_dir, "trigger")) == "none")

        wfile(dk.cover_conf, "cover=off\n")
        dk.cmd("cover-sync")
        dk.cmd("led blink")
        check("11c. cover-sync updates Hall.deepslp_wake_en=0 when cover=off, and led blink sets trigger=timer",
              rfile(os.path.join(gpio_dir, "Hall.deepslp_wake_en")) == "0"
              and rfile(os.path.join(led_dir, "trigger")) == "timer")

        # 11d. subscribe shell -> sleep_prepare -> light stays on until sleep_ready -> then cuts to 0 + enters screenSaver
        sh_sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        sh_sock.connect(dk.sock_path)
        sh_sock.settimeout(2.0)
        sh_sock.sendall(b"subscribe shell\n")
        assert sh_sock.recv(128).startswith(b"ok")
        dk.cmd("light set 12")
        dk.cmd("sleep")
        ev_prep = sh_sock.recv(256).decode(errors="replace")
        st_prep = dk.cmd("status")
        fl_during_prep = rfile(os.path.join(bl_dir, "brightness"))
        dk.cmd("sleep_ready")
        ev_sleep = sh_sock.recv(256).decode(errors="replace")
        st_slept = dk.cmd("status")
        fl_after_ready = rfile(os.path.join(bl_dir, "brightness"))
        sh_sock.close()
        check("11d. sleep_prepare keeps light on until sleep_ready, then cuts light and enters screenSaver",
              "event sleep_prepare" in ev_prep and "state=preparing" in st_prep and fl_during_prep == "25"
              and "event sleep" in ev_sleep and "state=screenSaver" in st_slept and fl_after_ready == "0",
              f"prep={ev_prep!r} st1={st_prep} fl1={fl_during_prep} sleep={ev_sleep!r} st2={st_slept} fl2={fl_after_ready}")
        dk.cmd("wake")

        # 11e. Persist light=0 and warmth=7 across daemon restart (0 must NOT be overwritten by INIT_LIGHT=10!)
        dk.cmd("light set 0")
        dk.cmd("warmth set 7")
        check("11e. Built-in battlog writes 13-column battery.tsv row",
              os.path.exists(blog) and "CAP%" in rfile(blog) and len(rfile(blog).splitlines()) >= 2, rfile(blog))
        row, end = [], time.time() + 7.0   # (a row every 5 s, the least the daemon takes)
        while time.time() < end and row[5:6] != ["podcasts"]:
            time.sleep(0.2)
            row = rfile(blog).splitlines()[-1].split()
        check("11e. … with the app in front, Wi-Fi, audio, Bluetooth and the hold as the shell said them in the run's folder",
              len(row) == 13 and row[5:10] == ["podcasts", "1", "1", "0", "2"] and row[12] == "S", row)
    finally:
        dk.close()

    dk2 = MockPowerd(extra_env={
        "CYBERSLATE_POWERD_FL_SYSFS": os.path.join(bl_dir, "brightness"),
        "CYBERSLATE_POWERD_WARM_SYSFS": os.path.join(wdir, "color"),
        "CYBERSLATE_POWERD_LIGHT_CONF": lconf,
        "CYBERSLATE_POWERD_INIT_LIGHT": "10",
        "CYBERSLATE_POWERD_INIT_WARMTH": "4",
    })
    try:
        check("11f. Restart restores persisted light=0 (never overwritten by INIT_LIGHT=10) and warmth=7",
              dk2.cmd("light get").startswith("ok 0 24 0") and dk2.cmd("warmth get") == "ok 7 10 0",
              f"light={dk2.cmd('light get')} warmth={dk2.cmd('warmth get')}")
    finally:
        dk2.close()
finally:
    shutil.rmtree(k2_tmp, ignore_errors=True)

# ---- 12. Standby (docs/device-contract.md, "The three states") ----
SB = {
    "CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "500",
    "CYBERSLATE_POWERD_SLEEP_PREP_MS": "0",
}


FL8 = 72   # level 8 on the stand-in's 0..2047 light


def wait_for(fn, secs=2.5):
    end = time.time() + secs
    while time.time() < end:
        if fn():
            return True
        time.sleep(0.03)
    return fn()


ds = MockPowerd(extra_env=SB)
try:
    # 12a. asked for from awake only; told to whoever listens; a stay keeps it there
    ds.cmd("stay headset")
    e0 = len(ds.events)
    r = ds.cmd("standby tap")
    ev = ds.wait_event("standby", start=e0)
    st = ds.cmd("status")
    check("12a. standby from awake: state=standby, event 'standby tap', the light as it was, stays=1",
          r == "ok standby" and ev == "standby tap" and "state=standby" in st and "raw=170" in st and "stays=1" in st,
          f"r={r!r} ev={ev!r} st={st}")
    check("12b. standby asked again is refused with the state it is in", ds.cmd("standby") == "err standby")

    # 12c. the light stays as it is in standby, and answers a set
    time.sleep(0.4)
    ds.cmd("light set 8")
    check("12c. standby's light stays lit, and a set there is lit at once",
          wait_for(lambda: rfile(ds.fl_file) == str(FL8)) and ds.cmd("light get").startswith("ok 8 24"), f"fl={rfile(ds.fl_file)} get={ds.cmd('light get')}")

    # 12e. stayed: no sleep and no suspend, well past both times
    time.sleep(0.9)
    check("12e. a stayed standby neither sleeps nor suspends",
          "state=standby" in ds.cmd("status") and not os.path.exists(ds.state_file), ds.cmd("status"))

    # 12f. `wake`: awake again, told as 'awake' (not a sleep's 'wake'), the light back up to the level
    e1 = len(ds.events)
    ds.cmd("wake tap")
    ev_a = ds.wait_event("awake", start=e1)
    ds.drain_events(0.1)
    lit = wait_for(lambda: rfile(ds.fl_file) == str(FL8))
    check("12f. wake from standby: event 'awake tap', none of a sleep's 'wake', state=active, the light at level 8",
          ev_a == "awake tap" and not [e for e in ds.events[e1:] if e.startswith("wake")]
          and "state=active" in ds.cmd("status") and lit, f"ev={ev_a!r} fl={rfile(ds.fl_file)} st={ds.cmd('status')}")

    # 12g. the last stay gone: it sleeps after its time, as any sleep is told
    ds.cmd("standby idle")
    e2 = len(ds.events)
    ds.cmd("unstay headset")
    time.sleep(0.25)
    still = "state=standby" in ds.cmd("status")
    ev_s = ds.wait_event("sleep", start=e2, secs=2.0)
    check("12g. unstayed, standby holds for its time and then sleeps (event 'sleep standby', light 0)",
          still and ev_s == "sleep standby" and "state=active" not in ds.cmd("status") and rfile(ds.fl_file) == "0",
          f"still={still} ev={ev_s!r} st={ds.cmd('status')}")
    e3 = len(ds.events)
    ds.cmd("wake")
    check("12h. the wake from that sleep is a sleep's 'wake', to awake, the light back",
          ds.wait_event("wake", start=e3) == "wake cmd" and "state=active" in ds.cmd("status")
          and rfile(ds.fl_file) == str(FL8), f"st={ds.cmd('status')} fl={rfile(ds.fl_file)}")

    # 12i. a stay given while unstayed starts the time over
    ds.cmd("standby tap")
    time.sleep(0.3)
    ds.cmd("stay audio")
    time.sleep(0.5)
    check("12i. a stay given in time keeps standby", "state=standby" in ds.cmd("status"), ds.cmd("status"))

    # 12j. Sleep asked for in standby sleeps at once, stays or not
    e4 = len(ds.events)
    ds.cmd("sleep")
    check("12j. `sleep` in a stayed standby sleeps", ds.wait_event("sleep", start=e4) == "sleep cmd", ds.cmd("status"))
    ds.cmd("wake")
    ds.cmd("unstay audio")

    # 12k. the power button in standby with no shell listening: the daemon's own way back to awake
    ds.cmd("stay headset")
    ds.cmd("standby tap")
    e5 = len(ds.events)
    ds.send_key(1); time.sleep(0.05); ds.send_key(0)
    check("12k. no shell listening: a press in standby goes awake",
          ds.wait_event("awake", start=e5) == "awake powerkey" and "state=active" in ds.cmd("status"), ds.cmd("status"))

    # 12l. with a shell listening the press is only told; the shell's going drops the stays
    sh = ds._connect()
    assert ds.cmd_on(sh, "subscribe shell") == "ok subscribed"
    ds.cmd("standby tap")
    e6 = len(ds.events)
    ds.send_key(1); time.sleep(0.05); ds.send_key(0)
    told = ds.wait_event("powerkey", start=e6)
    time.sleep(0.15)
    check("12l. a shell listening: a press in standby is told and decides nothing",
          told == "powerkey" and "state=standby" in ds.cmd("status"), ds.cmd("status"))
    e7 = len(ds.events)
    sh.close()
    gone = wait_for(lambda: "stays=0" in ds.cmd("status"))
    check("12m. the shell gone: its stays are dropped and the standby sleeps after its time",
          gone and ds.wait_event("sleep", start=e7, secs=2.0) == "sleep standby", ds.cmd("status"))
finally:
    ds.close()

# ---- 13. The light never snaps; no warmth while an app shows colour ----
wtmp = tempfile.mkdtemp(prefix="powerd-warm-")
wfile(os.path.join(wtmp, "color"), "3\n")
wfile(os.path.join(wtmp, "max_color"), "10\n")
dl = MockPowerd(extra_env={"CYBERSLATE_POWERD_FADE_MS": "400", "CYBERSLATE_POWERD_SLEEP_PREP_MS": "0",
                           "CYBERSLATE_POWERD_SUSPEND_DELAY_MS": "60000",
                           "CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000", "CYBERSLATE_POWERD_STIR_MS": "1200",
                           "CYBERSLATE_POWERD_WARM_SYSFS": os.path.join(wtmp, "color"), "CYBERSLATE_POWERD_WARM_INV": "0"})
try:
    def raw():   # (read again when caught between the daemon's truncate and its write)
        for _ in range(20):
            v = rfile(dl.fl_file)
            if v:
                return int(v)
            time.sleep(0.005)
        return -1

    dl.cmd("light set 24")
    time.sleep(0.15)
    mid = raw()
    check("13a. a set fades: partway after 150 ms, there after 600, and `light get` says the new level at once",
          170 < mid < 2047 and wait_for(lambda: raw() == 2047, 1.5) and dl.cmd("light get").startswith("ok 24 24"), f"mid={mid} end={raw()}")
    dl.cmd("sleep")
    time.sleep(0.15)
    mid = raw()
    check("13b. a sleep fades the light out", 0 < mid < 2047 and wait_for(lambda: raw() == 0, 1.5), f"mid={mid} end={raw()}")
    dl.cmd("wake")
    time.sleep(0.15)
    mid = raw()
    check("13c. the wake fades it back to the level", 0 < mid < 2047 and wait_for(lambda: raw() == 2047, 1.5), f"mid={mid} end={raw()}")
    r_f0 = dl.cmd("light fade 6 0")
    time.sleep(0.15)
    mid = raw()
    check("13c2. `light fade LEVEL 0` is no snap: it goes by the daemon's own time",
          r_f0 == "ok fading 6 400" and 37 < mid < 2047 and wait_for(lambda: raw() == 37, 1.5), f"r={r_f0!r} mid={mid} end={raw()}")

    wraw = lambda: rfile(os.path.join(wtmp, "color"))
    dl.cmd("warmth set 6")
    sh = dl._connect()
    assert dl.cmd_on(sh, "subscribe shell") == "ok subscribed"
    r_on = dl.cmd("warmth ref on")
    check("13d. an app shows colour: no warmth lit, the user's kept and told",
          r_on == "ok" and wraw() == "0" and dl.cmd("warmth get") == "ok 6 10 1", f"raw={wraw()} get={dl.cmd('warmth get')}")
    dl.cmd("warmth ref off")
    check("13e. the app gone from the front: the user's warmth again", wraw() == "6" and dl.cmd("warmth get") == "ok 6 10 0", wraw())
    dl.cmd("warmth ref on")
    sh.close()
    check("13f. the shell gone while an app showed colour: the user's warmth again",
          wait_for(lambda: wraw() == "6", 1.5) and dl.cmd("warmth get") == "ok 6 10 0", f"raw={wraw()} get={dl.cmd('warmth get')}")

    # 13g-i. the night's hours: the light never under 1, awake and in standby, and the night's own warmth
    sh = dl._connect()
    assert dl.cmd_on(sh, "subscribe shell") == "ok subscribed"
    dl.cmd("light set 0")
    wait_for(lambda: raw() == 0, 1.5)
    dl.cmd("night on 3")
    check("13g. night: a light set to 0 is lit at 1 and still told as 0; the warmth is the night's",
          wait_for(lambda: raw() == 7, 1.5) and dl.cmd("light get").startswith("ok 0 24") and wraw() == "3" and dl.cmd("warmth get") == "ok 6 10 0",
          f"raw={raw()} get={dl.cmd('light get')} warm={wraw()}")
    dl.cmd("stay headset")
    dl.cmd("standby tap")
    time.sleep(1.2)
    check("13h. night: standby keeps the light at 1", raw() == 7 and "state=standby" in dl.cmd("status"), f"raw={raw()}")
    dl.cmd("wake")
    dl.cmd("night off")
    check("13i. the night over: the light at the user's 0 and the day's warmth",
          wait_for(lambda: raw() == 0, 1.5) and wraw() == "6", f"raw={raw()} warm={wraw()}")
    sh.close()

    # 13j-n. standby: the slate moved, its screen touched or a front button pressed (`stir`) lights a light that is
    #         at 0, at 1, for its time from the last of them; awake and asleep it does nothing
    dl.cmd("light set 0")
    wait_for(lambda: raw() == 0, 1.5)
    r_aw = dl.cmd("stir")
    time.sleep(0.5)
    check("13j. awake, a stir lights nothing", r_aw == "ok" and raw() == 0, f"r={r_aw!r} raw={raw()}")
    dl.cmd("stay headset")
    dl.cmd("standby tap")
    time.sleep(0.5)
    dark = raw()
    r_sb = dl.cmd("stir")
    lit = wait_for(lambda: raw() == 7, 1.5)
    time.sleep(0.7)
    dl.cmd("stir")   # (moved again: its time starts over)
    time.sleep(0.8)
    held = raw()
    check("13k. standby: the light at 0 is lit at 1 by a stir, still told as 0, and a second one keeps it lit",
          dark == 0 and r_sb == "ok lit" and lit and held == 7 and dl.cmd("light get").startswith("ok 0 24"),
          f"dark={dark} r={r_sb!r} lit={lit} held={held} get={dl.cmd('light get')}")
    check("13l. … and still for its time, it is at the owner's 0 again", wait_for(lambda: raw() == 0, 2.5), f"raw={raw()}")
    dl.cmd("light set 8")
    wait_for(lambda: raw() == FL8, 1.5)
    dl.cmd("stir")
    time.sleep(0.6)
    check("13m. a light that is on is left as it is by a stir", raw() == FL8 and dl.cmd("light get").startswith("ok 8 24"), f"raw={raw()}")
    dl.cmd("light set 0")
    wait_for(lambda: raw() == 0, 1.5)
    dl.cmd("stir")
    wait_for(lambda: raw() == 7, 1.5)
    dl.cmd("wake")
    back = wait_for(lambda: raw() == 0, 1.5)
    dl.cmd("standby tap")
    dl.cmd("stir")
    wait_for(lambda: raw() == 7, 1.5)
    dl.cmd("sleep")
    out = wait_for(lambda: raw() == 0, 1.5)
    r_sl = dl.cmd("stir")
    time.sleep(0.6)
    check("13n. lit by a stir: awake again it is the owner's 0, a sleep puts it out, and asleep a stir lights nothing",
          back and out and r_sl == "ok" and raw() == 0 and "state=screenSaver" in dl.cmd("status"),
          f"back={back} out={out} r={r_sl!r} raw={raw()} st={dl.cmd('status')}")
    dl.cmd("wake")
    dl.cmd("unstay headset")

    # 14. one daemon: a second copy neither starts nor takes the first one's socket
    e2 = dict(os.environ, CYBERSLATE_POWERD_SOCK=dl.sock_path, CYBERSLATE_POWERD_NO_NETLINK="1")
    r1 = subprocess.run([POWERD, "status"], env=e2, capture_output=True, text=True, timeout=10)
    r2 = subprocess.run([POWERD], env=e2, capture_output=True, text=True, timeout=10)
    check("14. run with a word after its name, or again with nothing: it ends at once and the first daemon still answers",
          r1.returncode == 2 and "--cmd status" in r1.stderr and r2.returncode == 1 and os.path.exists(dl.sock_path)
          and "state=active" in dl.cmd("status"), f"r1={r1.returncode} {r1.stderr!r} r2={r2.returncode} st={dl.cmd('status')}")
finally:
    dl.close()
    shutil.rmtree(wtmp, ignore_errors=True)

# ---- 15. the daemon's start: the light fades from what the panel has to the kept level ----
def start_fade(env, to_raw):
    """A daemon started over a dark panel with a fade time: (the level it tells at once, the light seen partway, the
    light there at the end)"""
    dn = MockPowerd(extra_env=dict(env, CYBERSLATE_POWERD_FADE_MS="1500"), init_fl="0\n")
    try:
        def raw():
            v = rfile(dn.fl_file)
            return int(v) if v else -1   # (caught between the daemon's truncate and its write)
        get = dn.cmd("light get")
        part = wait_for(lambda: 0 < raw() < to_raw, 1.0)
        return get, part, wait_for(lambda: raw() == to_raw, 3.0)
    finally:
        dn.close()

ltmp = tempfile.mkdtemp(prefix="powerd-start-")
try:
    wfile(os.path.join(ltmp, "light.conf"), "light=20\n")
    get, part, there = start_fade({"CYBERSLATE_POWERD_LIGHT_CONF": os.path.join(ltmp, "light.conf")}, 840)
    check("15a. started over a dark panel: the kept level is told at once and the light fades up to it",
          get.startswith("ok 20 24") and part and there, f"get={get!r} part={part} there={there}")
    get, part, there = start_fade({"CYBERSLATE_POWERD_INIT_LIGHT": "15"}, 302)
    check("15b. … and so does the first start's level, with none kept", get.startswith("ok 15 24") and part and there,
          f"get={get!r} part={part} there={there}")
finally:
    shutil.rmtree(ltmp, ignore_errors=True)

# ---- 16. `poweroff` and `reboot`: told, the light faded out, then the slate's own way down, once ----
def lines(d, word): return [l for l in rfile(d.hooks_log).splitlines() if l.split()[:1] == [word]]

dp = MockPowerd(extra_env={"CYBERSLATE_POWERD_FADE_MS": "600", "CYBERSLATE_POWERD_SLEEP_PREP_MS": "0"})
try:
    def raw():
        v = rfile(dp.fl_file)
        return int(v) if v else -1   # (caught between the daemon's truncate and its write)
    e0 = len(dp.events)
    r_po = dp.cmd("poweroff")
    ev_po = dp.wait_event("poweroff", start=e0)
    early = lines(dp, "poweroff")
    part = wait_for(lambda: 0 < raw() < 170, 0.5)
    check("16a. `poweroff`: answered and told at once, the light fading out, and its command not run before that",
          r_po == "ok poweroff" and ev_po == "poweroff" and early == [] and part, f"r={r_po!r} ev={ev_po!r} early={early} raw={raw()}")
    r_again = (dp.cmd("poweroff"), dp.cmd("reboot"))   # (asked again while it fades: the one under way)
    ran = wait_for(lambda: lines(dp, "poweroff") == ["poweroff"], 3.0)
    out = raw()
    dp.cmd("light set 9")
    dp.cmd("sleep")
    time.sleep(0.7)   # (well past the stand-in's suspend delay and its grace)
    check("16b. the light out, then the stand-in poweroff: once, however often it is asked, and no reboot",
          ran and out == 0 and r_again == ("ok poweroff", "ok poweroff") and lines(dp, "poweroff") == ["poweroff"]
          and lines(dp, "reboot") == [], f"ran={ran} out={out} again={r_again} hooks={rfile(dp.hooks_log)!r}")
    check("16c. being turned off, nothing lights the slate and it does not suspend; the owner's level is kept",
          raw() == 0 and dp.cmd("light get").startswith("ok 9 24") and not os.path.exists(dp.state_file),
          f"raw={raw()} get={dp.cmd('light get')} st={dp.cmd('status')}")
finally:
    dp.close()

dp = MockPowerd()
try:
    # the script the shell runs with no daemon, where the daemon looks for it: failing once, then stopping the daemon
    wfile(dp.startup_sh, f"""#!/bin/sh
echo "script $1 pgid=$(ps -o pgid= -p $$ | tr -d ' ')" >> {dp.hooks_log}
[ -f {dp.tmp}/fail ] && exit 3
kill {dp.p.pid}
sleep 0.4
echo "after $1" >> {dp.hooks_log}
""")
    wfile(f"{dp.tmp}/fail", "")
    dp.cmd("light set 12")
    e0 = len(dp.events)
    r_rb = dp.cmd("reboot")
    ev_rb = dp.wait_event("reboot", start=e0)
    ran = wait_for(lambda: len(lines(dp, "script")) == 1, 3.0)
    lit = wait_for(lambda: rfile(dp.fl_file) == "170", 3.0)
    check("16d. `reboot`: told, and the script is what runs (`sh SCRIPT reboot`), not the kernel's command",
          r_rb == "ok reboot" and ev_rb == "reboot" and ran and lines(dp, "script")[0].startswith("script reboot ")
          and lines(dp, "reboot") == [], f"r={r_rb!r} ev={ev_rb!r} hooks={rfile(dp.hooks_log)!r}")
    check("16e. its command failed: the slate is up, lit at the owner's level again, and can be asked again",
          lit and "state=active" in dp.cmd("status"), f"fl={rfile(dp.fl_file)} st={dp.cmd('status')}")
    os.unlink(f"{dp.tmp}/fail")
    r_po = dp.cmd("poweroff")
    wait_for(lambda: lines(dp, "after") != [], 4.0)
    sc = lines(dp, "script")
    try: gone = dp.p.wait(timeout=3.0) is not None
    except subprocess.TimeoutExpired: gone = False
    check("16f. asked again: the script runs in a session of its own, stops the daemon, and goes on after it",
          r_po == "ok poweroff" and len(sc) == 2 and sc[1].startswith("script poweroff pgid=")
          and sc[1].split("pgid=")[1] != str(os.getpgid(os.getpid())) and gone and lines(dp, "after") == ["after poweroff"]
          and rfile(dp.fl_file) == "0" and lines(dp, "poweroff") == [], f"r={r_po!r} gone={gone} hooks={rfile(dp.hooks_log)!r}")
finally:
    dp.close()

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
