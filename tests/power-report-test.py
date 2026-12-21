#!/usr/bin/env python3
"""
tests/power-report-test.py — tools/kindle/power-report.py against logs made up here (no Kindle, no build; ~1 s), covering
battery.tsv's 13 columns, apps.txt's "awake:" / "hold:" / "wake: by" lines, old months in logs/YYYY-MM/, and
battery.tsv.1:
  odd    2026-11-28 → 30 (clean days, in 2026-11/) and three days that hold each oddity once
  clean  the clean days alone: no oddity
  old    odd's days in the earlier 9-column format (without the awake:/hold:/wake: lines), plus a radio turned on asleep
The fixture is build() below: nothing of it is kept in the repo.
    python3 -I tests/power-report-test.py [ignored: check.sh passes the host binary]
    python3 -I tests/power-report-test.py --write DIR     writes DIR/odd, DIR/clean, DIR/old and each one's report.txt
"""
import datetime, os, shutil, subprocess, sys, tempfile, zoneinfo

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TZ = zoneinfo.ZoneInfo("America/Los_Angeles")
HEAD9 = "# EPOCH CAP% CHARGE_mAh mA STATUS APP WIFI AUDIO ASLEEP (battlog.c)\n"
HEAD13 = "# EPOCH CAP% CHARGE_mAh mA STATUS APP WIFI AUDIO ASLEEP BT LIGHT IDLE_s HOLD (battlog.c)\n"
NEW = ("awake: ", "hold: ", "wake: by ")   # newer apps.txt lines absent from older logs


def ep(s): return int(datetime.datetime.strptime(s, "%Y-%m-%d %H:%M:%S").replace(tzinfo=TZ).timestamp())
def st(t): return datetime.datetime.fromtimestamp(t, TZ).strftime("%Y-%m-%d %H:%M:%S")


class Fix:
    def __init__(self):
        self.apps, self.sleep, self.wakes, self.ssh, self.rows = [], [], [], [], []
        self.mah, self.slept, self.stay_from, self.last_touch = 1000.0, None, None, 0
        self.file = "apps.txt"   # the log of our app's process: logs/NAME.txt of the name it was started as

    def log(self, t, text): self.apps.append((t, text, self.file))

    def row(self, t, ma, app, wifi, audio, asleep, bt, light, hold):
        self.mah -= ma / 60
        hold = "".join(c for c in "PJSDKL" if c in hold or (c == "D" and self.stay_from and t >= self.stay_from)) or "-"
        self.rows.append((t, int(self.mah * 100 / 1046), int(self.mah), ma, "D", app, wifi, audio, asleep, bt, light,
                          t - self.last_touch, hold))

    def sess(self, start, app="reader", touched=5, playing=0, idle=0, *, wifi=0, bt=0, light=8, hold="", ma=30,
             power0=True, end="power: the shortcuts' Sleep: the Kindle sleeps", by_hand=True, power1=True, asleep=1,
             asleep_wifi=0, asleep_light=0, sound="the player"):
        """awake from START: TOUCHED minutes with a hand on it, PLAYING minutes of sound untouched, IDLE seconds
        untouched and silent; then END is logged and (POWER1) the Kindle sleeps, ASLEEP lines of battery.tsv after it"""
        t0 = start if isinstance(start, int) else ep(start)
        t_play = t0 + touched * 60
        t_idle = t_play + playing * 60
        t_end = t_idle + idle
        if self.slept is not None:
            self.sleep.append((t0, f"sleep: woke after {t0 - self.slept} s"))
            self.wakes.append((t0, f" asleep {(t0 - self.slept) // 60}m{(t0 - self.slept) % 60:02d}s; repaint 30 ms after the wake line; to 8.4 s: the frame held"))
        if power0:
            self.log(t0 - 1, "power button: the press that woke it: nothing")
            self.log(t0, "power 0: awake; the radios as they were")
        else:
            self.log(t0, "wake: power 0 never came (powerd is active): the wake's work now")
        self.log(t0 + 1, "wake: by the power button (outOfScreenSaver 1; not suspended)")
        self.log(t0 + 2, "lock: unlocked 1.7 s after the wake")
        if self.slept is not None and not any(x[0] == t0 + 2 and x[1].startswith("hold: lock off") for x in self.apps):
            self.log(t0 + 2, f"hold: lock off (unlocked or closed, after {(t0 + 2 - self.slept) // 60} min)")
        self.log(t0 + 3, f"open {app}")
        if playing:
            self.log(t_play, f"hold: playing on ({sound})")
            d = f"{playing} min" if playing < 60 else f"{playing // 60} h {playing % 60:02d} min"
            self.log(t_idle, f"hold: playing off (paused, after {d})")
        t = t0 + 55
        while t < t_end:
            ph = "touch" if t <= t_play else "play" if t <= t_idle else "idle"
            if ph == "touch": self.last_touch = t - 10 - (t // 60 * 13) % 40
            elif self.last_touch < t_play - 60: self.last_touch = t_play - 20
            self.row(t, ma + (15 if ph == "play" else 0), app, wifi, int(ph == "play"), 0, bt, light, hold + ("P" if ph == "play" else ""))
            t += 60
        for k in range(1, idle // 600 + 1):   # awake.c's watch: every 10 min untouched and silent, 3 s late
            w = t_idle + k * 600 + 3
            if w >= t_end or playing: break
            names = [n for c, n in (("J", "job"), ("S", "SSH"), ("D", "Stay on"), ("K", "stay-awake")) if c in hold]
            self.log(w, f"awake: {k * 10} min untouched, nothing playing: held by {', '.join(names) if names else 'nothing known (%d min past the limit)' % (k * 10 - 10)}")
        if by_hand:
            self.log(t_end - 3, "power button: the menu")
            self.log(t_end - 3, "open power_menu")
        self.log(t_end - 1, end)
        if not power1: return t_end
        self.log(t_end, "hold: lock on (armed for the sleep)")
        self.log(t_end, "power 1: staying (Start up: Apps); " + ("Wi-Fi off in 100 s if still asleep, Bluetooth with it" if wifi else
                                                                 "Wi-Fi was off, Bluetooth " + ("left on" if bt else "was off")))
        for k in range(asleep):
            self.row(t_end + 55 + 60 * k, 3, app, wifi if k == 0 else asleep_wifi, 0, 1, bt, asleep_light, hold + "L")
        self.sleep.append((t_end + 95 + 60 * max(0, asleep - 1), "sleep: suspending: mem"))
        self.slept = t_end
        return t_end

    def write(self, d, old=False):
        """the logs as the Kindle keeps them: November in D/2026-11/, 12-01's battery lines in battery.tsv.1"""
        shutil.rmtree(d, ignore_errors=True)
        dec, dec2 = ep("2026-12-01 00:00:00"), ep("2026-12-02 00:00:00")
        files = {}
        def put(t, name, line): files.setdefault(("2026-11/" if t < dec else "") + name, []).append((t, line))
        for name, evs in ((None, self.apps), ("sleep.txt", self.sleep), ("wakes.txt", self.wakes), ("sshd/ssh.txt", self.ssh)):
            for t, text, *file in evs:
                if old and text.startswith(NEW): continue
                put(t if name != "sshd/ssh.txt" else dec, name or file[0], f"{st(t)} {text}\n")
        for r in self.rows:
            put(r[0], "battery.tsv.1" if dec <= r[0] < dec2 else "battery.tsv", " ".join(str(x) for x in (r[:9] if old else r)) + "\n")
        for name, lines in files.items():
            p = os.path.join(d, name)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "w") as f:
                if "battery.tsv" in name: f.write(HEAD9 if old else HEAD13)
                f.writelines(line for _, line in sorted(lines, key=lambda x: x[0]))


def build(odd=True, event=False):
    F = Fix()
    # ---- 2026-11-28 evening, asleep 36 h, 2026-11-30: clean days ----
    # a download at the sleep: its hold, and the lock's, wait out the sleep (36 h on the clock, minutes of running)
    t = ep("2026-11-28 20:00:00")
    F.log(t + 30, "hold: job on (Podcasts is fetching)")
    F.sess(t, "podcasts", touched=5, hold="J")
    t = ep("2026-11-30 08:00:00")
    F.log(t + 32, "hold: job off (not asked for 30 s, after 36 h 00 min)")
    F.log(t + 2, "hold: lock off (unlocked or closed, after 35 h 55 min)")
    # reading 20 min, put down: asleep by itself 10 min later
    n = len(F.rows)
    F.sess(t, "reader", touched=20, idle=600, by_hand=False, end="power: untouched for powerd's screenSaverTimeout: the Kindle sleeps")
    F.rows[n] = F.rows[n][:12] + ("J",)
    # the gauge's counter stood still through the 36 h suspend; it corrects by 40 mAh in the first step after the wake
    F.mah -= 40
    F.rows[n + 1:] = [r[:1] + (int((r[2] - 40) * 100 / 1046), r[2] - 40) + r[3:] for r in F.rows[n + 1:]]
    # Podcasts over Bluetooth for an hour, paused from the headphones: asleep by itself 10 min later. The player was
    # brought back by itself (a deploy, the headphones' Play): that process logs to podcasts.txt, till Apps starts again
    t = ep("2026-11-30 12:00:00")
    F.log(t - 3600, "signal 15: exiting"); F.log(t - 3600, "apps exit 0")
    F.file = "podcasts.txt"
    F.log(t - 3590, "podcasts start (pid 2222, uptime 5599.32 s; ui in 65 ms)")
    F.log(t + 60, "hold: Bluetooth on (connected: Buds)")
    e = F.sess(t, "podcasts", touched=2, playing=60, idle=600, bt=2, light=1, by_hand=False, end="audiobooks: paused 600 s: the Kindle sleeps")
    F.log(e + 100, "hold: Bluetooth off (off: asleep, after 72 min)")
    F.log(e + 101, "podcasts exit 0")
    F.file = "apps.txt"
    F.log(e + 102, "apps start (pid 3333, uptime 9999.00 s; ui in 60 ms)")
    # Papers 10 min: Wi-Fi on for it, off by itself 5 min after it's left; then the user's Sleep
    t = ep("2026-11-30 18:00:00")
    F.log(t + 5, "wifi: needed by papers"); F.log(t + 5, "wifi: on (papers)"); F.log(t + 8, "wifi: radio on (event)")
    F.log(t + 600, "open apps"); F.log(t + 601, "wifi: papers is done with it (300 s more)")
    F.log(t + 902, "wifi: nothing needs it: off"); F.log(t + 902, "wifi: off (nothing needs it); Bluetooth on again if it was on")
    F.log(t + 904, "wifi: radio off (event)")
    F.sess(t, "papers", touched=15, wifi=1, ma=50)
    F.rows[-1] = F.rows[-1][:6] + (0,) + F.rows[-1][7:]   # (off already at the sleep)
    F.sess("2026-11-30 18:20:00", "reader", touched=10)
    if not odd: return F
    # ---- 2026-12-01 ----
    # 1 awake untouched past the limit: SSH started, the Kindle put down 30 min
    t = ep("2026-12-01 09:00:00")
    F.ssh += [(t + 8, "Turning Wi-Fi on."), (t + 10, "SSH on 10.0.0.2 port 2222. Stays awake, stops itself after 2 h.")]
    F.log(t + 9, "wifi: radio on (event)"); F.log(t + 12, "hold: SSH on (it stops by itself after 2 h)")
    e = F.sess(t, "apps", touched=5, idle=1800, wifi=1, hold="S", ma=42)
    F.log(e + 99, "sleep: Wi-Fi off, Bluetooth with it (the suspend's countdown)"); F.log(e + 100, "wifi: radio off (event)")
    F.log(e + 100, "hold: SSH off (sshd stopped: asleep, after 37 min)"); F.ssh.append((e + 100, "SSH stopped."))
    # 2 a wake within 10 s of a sleep (and Bluetooth on with nothing connected for 10 min: its cost against off)
    e = F.sess("2026-12-01 14:00:00", "reader", touched=5, bt=1, ma=33, asleep=0)
    F.sess(e + 4, "reader", touched=5, bt=1, ma=33)
    # 3 a wake with no power 0
    F.sess("2026-12-01 20:00:00", "reader", touched=5, power0=False)
    # ---- 2026-12-02 ----
    # 4 a radio on asleep: Wi-Fi still up 6 min into a sleep (old: turned on 10 min into it)
    t = ep("2026-12-02 08:00:00")
    F.log(t + 20, "wifi: on (you)"); F.log(t + 23, "wifi: radio on (event)")
    F.log(t + 60, "hold: Stay on on (sshd/stay-on is there: SSH never stops by itself, a paused player doesn't sleep the Kindle)")
    F.ssh += [(t + 60, "Stay on switched ON (the test)"), (t + 120, "SSH login from 10.0.0.9")]   # 8 the last login for 24 h+
    F.stay_from = t + 60
    e = F.sess(t, "wifi", touched=5, wifi=1, asleep=1 if event else 6, asleep_wifi=0 if event else 1)
    if event: F.log(e + 100, "wifi: radio off (event)"); F.log(e + 600, "wifi: radio on (event)"); F.log(e + 660, "wifi: radio off (event)")
    else: F.log(e + 400, "wifi: radio off (event)")
    # 5 the light on asleep
    F.sess("2026-12-02 12:00:00", "reader", touched=5, asleep=3, asleep_light=9)
    # 7 a sleep asked that did not come
    e = F.sess("2026-12-02 18:00:00", "reader", touched=5, power1=False)
    F.slept = None
    F.sess(e + 1, "reader", touched=3)
    F.apps = [x for x in F.apps if not (x[0] in (e, e + 1, e + 2, e + 3) and x[1].startswith(("power 0", "power button: the press", "wake: by", "lock: ", "hold: lock")))]
    # 6 a hold older than a day: Pink Noise left playing 25 h
    F.sess("2026-12-02 21:00:00", "pinknoise", touched=1, playing=25 * 60 + 9, bt=2, light=0, sound="Pink Noise")
    return F


def run(d, *more):
    r = subprocess.run([sys.executable, "-I", f"{root}/tools/kindle/power-report.py", "--dir", d, "--days", "6", *more],
                       capture_output=True, text=True)
    return r.returncode, r.stdout, r.stderr


KINDS = ("awake untouched past the limit", "a wake within 10 s of a sleep", "a wake with no power 0", "a radio on asleep",
         "the light on asleep", "a hold older than a day", "a sleep asked that did not come", "Stay on set with no login for 24 h")
ok = []
def check(name, good, why=""):
    ok.append(bool(good))
    print(("ok   " if good else "FAIL ") + name + ("" if good or not why else f": {why}"))
def odds(out): return [l for l in out.splitlines() if l[:1].isdigit() and ". 20" in l[:6]]
def has(lines, when, kind, *words): return any(f". {when}" in l and f"  {kind}: " in l and all(w in l for w in words) for l in lines)


def main():
    keep = sys.argv[2] if len(sys.argv) > 2 and sys.argv[1] == "--write" else None
    tmp = keep or tempfile.mkdtemp(prefix="power-report-test.")
    os.makedirs(tmp, exist_ok=True)
    dirs = {n: os.path.join(tmp, n) for n in ("odd", "clean", "old")}
    for n in ("kindle", "fetched", "kssh", "none"): assert n not in dirs
    build().write(dirs["odd"]); build(odd=False).write(dirs["clean"]); build(event=True).write(dirs["old"], old=True)

    rc, out, err = run(dirs["odd"])
    if keep: open(os.path.join(dirs["odd"], "report.txt"), "w").write(out)
    o = odds(out)
    last = out.strip().splitlines()[-1] if out.strip() else ""
    check("odd: a report, exit status 0", rc == 0 and not err, f"{rc} {err[-300:]}")
    check("odd: the last line is \"8 oddities\"", last == "8 oddities", last)
    check("odd: each kind once", all(sum(f"  {k}: " in l for l in o) == 1 for k in KINDS),
          "; ".join(f"{sum(f'  {k}: ' in l for l in o)} {k}" for k in KINDS))
    check("odd: awake untouched past the limit: 12-01 09:04, 30 min, held by SSH",
          has(o, "2026-12-01 09:04:", KINDS[0], "30.", "held by SSH", "limit 10 min; IDLE_s", "the shortcuts' Sleep"))
    check("odd: a wake within 10 s of a sleep: 12-01 14:05:04", has(o, "2026-12-01 14:05:04", KINDS[1], "4 s after"))
    check("odd: a wake with no power 0: 12-01 20:00:00", has(o, "2026-12-01 20:00:00", KINDS[2]))
    check("odd: a radio on asleep: Wi-Fi, 12-02 08:07", has(o, "2026-12-02 08:07:", KINDS[3], "Wi-Fi up in 4 lines"))
    check("odd: the light on asleep: 12-02 12:05, level 9", has(o, "2026-12-02 12:05:", KINDS[4], "the light at 9 in 3 lines"))
    check("odd: a hold older than a day: playing, 12-03 21:0x (24 h of running after it began)", has(o, "2026-12-03 21:0", KINDS[5], "playing: on since 2026-12-02 21:01:00", "25 h 09 of it not suspended"))
    check("odd: a sleep asked that did not come: 12-02 18:04:59", has(o, "2026-12-02 18:04:59", KINDS[6]))
    check("odd: Stay on set with no login for 24 h: 12-03 08:02", has(o, "2026-12-03 08:02:00", KINDS[7]))
    check("odd: nothing odd on the clean days (a job's hold and the lock's across a 36 h sleep aren't a day old)",
          not any(". 2026-11-30 " in l or ". 2026-11-29 " in l or ". 2026-11-28 " in l for l in o))
    check("odd: the new columns and the old month's folder read", "with BT LIGHT IDLE_s HOLD" in out and "\n11-30 12:00:00 → 13:12:00" in out and "\n12-01 09:00:00 → 09:35:00" in out)
    check("odd: Wi-Fi by need: papers, off by itself", any("on by papers; needs: papers; off: nothing needed it" in l for l in out.splitlines()))
    check("odd: Bluetooth on idle against off: +3.0 mA", "idle Bluetooth costs +3.0 mA" in out)
    days = {l.split()[0]: l.split("|") for l in out.splitlines() if l.startswith("2026-1") and l.count("|") >= 4}
    slept = sum(float(days[d][1].split()[3]) for d in ("2026-11-28", "2026-11-29", "2026-11-30") if d in days)
    check("odd: the gauge's 40 mAh correction after a 36 h suspend counts to the sleep, over its days, not as a jump",
          40 <= slept <= 46 and "jump" not in days.get("2026-11-30", [""])[-1], f"{slept} {days.get('2026-11-30')}")
    check("odd: the lines that show it are quoted", "     apps.txt: 2026-12-01 09:15:03 awake: 10 min untouched, nothing playing: held by SSH" in out
          or "     apps.txt: 2026-12-01 09:35:03 awake:" in out or "apps.txt: 2026-12-01 09:25:03 awake: 20 min untouched" in out
          or "apps.txt: 2026-12-01 09:34:" in out)

    o_odd = o
    rc, out2, err = run(dirs["odd"], "--oddities")
    check("--oddities: only the list, the same one", rc == 0 and odds(out2) == o and "AWAKE SESSIONS" not in out2 and out2.strip().endswith("8 oddities"))

    rc, out, err = run(dirs["clean"])
    if keep: open(os.path.join(dirs["clean"], "report.txt"), "w").write(out)
    check("clean: \"0 oddities\", exit status 0", rc == 0 and not err and out.strip().endswith("\n0 oddities") and not odds(out),
          (odds(out) or [out.strip()[-80:] + err[-200:]])[0][:200])
    check("clean: the player's own log (podcasts.txt) read with apps.txt: its hour of sound, its sleep by itself",
          "of apps.txt + podcasts.txt" in out and "\n11-30 12:00:00 → 13:12:00" in out and "2/60/10/0" in out
          and "ended: audiobooks: paused 600 s: the Kindle sleeps · held: playing 60" in out)

    rc, out, err = run(dirs["old"])
    if keep: open(os.path.join(dirs["old"], "report.txt"), "w").write(out)
    o = odds(out)
    check("old (9 columns): a report, exit status 0", rc == 0 and not err and "9 columns" in out and out.strip().splitlines()[-1].endswith(" oddities"), err[-300:])
    check("old: awake untouched past the limit, by apps.txt's lines, held by SSH (ssh.txt)",
          has(o, "2026-12-01 09:0", KINDS[0], "held by SSH", "no touch column"))
    check("old: a wake within 10 s, no power 0, a sleep that did not come, Stay on with no login",
          has(o, "2026-12-01 14:05:04", KINDS[1]) and has(o, "2026-12-01 20:00:00", KINDS[2]) and has(o, "2026-12-02 18:04:59", KINDS[6])
          and has(o, "2026-12-03 08:02:00", KINDS[7]))
    check("old: a radio turned on asleep", has(o, "2026-12-02 08:15:00", KINDS[3], "wifi: radio on (event)"))
    check("old: no light, no hold (not in these logs), and it says so",
          not any(f"  {KINDS[4]}: " in l or f"  {KINDS[5]}: " in l for l in o) and "NOT TOLD BY THESE LOGS" in out and "no IDLE_s" in out)

    # --ssh: the fetch, with a stand-in for tools/kssh that runs the command here, DIR as the Kindle's /mnt/us
    kindle, got, fake = os.path.join(tmp, "kindle"), os.path.join(tmp, "fetched"), os.path.join(tmp, "kssh")
    shutil.rmtree(kindle, ignore_errors=True); shutil.rmtree(got, ignore_errors=True)
    shutil.copytree(dirs["odd"], os.path.join(kindle, "cyberslate", "logs"), ignore=shutil.ignore_patterns("report.txt"))
    shutil.move(os.path.join(kindle, "cyberslate", "logs", "sshd"), os.path.join(kindle, "sshd"))
    open(os.path.join(kindle, "cyberslate", "logs", "touch.txt"), "w").write("x" * 4096)
    open(fake, "w").write(f"#!/bin/sh\nshift\nexec sh -c \"$(printf '%s' \"$*\" | sed 's|/mnt/us|{kindle}|')\"\n")
    os.chmod(fake, 0o755)
    now = datetime.datetime.now(TZ)
    days = (now - datetime.datetime(2026, 11, 26, tzinfo=TZ)).days + 1   # (the fixture's days, from whenever this runs)
    r = subprocess.run([sys.executable, "-I", f"{root}/tools/kindle/power-report.py", "--ssh", "cyberslate.local", "--days", str(max(days, 6)), "--save", got, "--oddities"],
                       capture_output=True, text=True, env=dict(os.environ, POWER_REPORT_KSSH=fake))
    have = sorted(os.path.relpath(os.path.join(a, f), got) for a, _, fs in os.walk(got) for f in fs)
    check("--ssh: every log fetched (the months' folders, .1, sshd/ssh.txt), not touch.txt; the same oddities",
          r.returncode == 0 and "battery.tsv.1" in have and "sshd/ssh.txt" in have and "2026-11/podcasts.txt" in have and "2026-11/battery.tsv" in have
          and "touch.txt" not in have and odds(r.stdout) == o_odd,
          f"{r.returncode} {have} {r.stderr[-200:]} {r.stdout[-200:]}")

    rc, out, err = run(os.path.join(tmp, "none"))
    check("no logs: said on stderr, exit status 2, no report", rc == 2 and "no battery.tsv or apps.txt" in err and not out)
    if not keep: shutil.rmtree(tmp, ignore_errors=True)
    print("all as expected" if all(ok) else "NOT as expected")


main()
