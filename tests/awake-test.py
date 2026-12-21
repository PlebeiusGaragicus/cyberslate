#!/usr/bin/env python3
"""
tests/awake-test.py — who keeps the Kobo awake, seen and logged (src/boot/awake.c, battlog.c's four columns,
sys.c's logs by month), on the Mac:
  - hold: NAME on/off lines for SSH, Stay on, charger, Bluetooth, job, lock
  - awake: … held by SSH / sleeps in 10 min
  - wake: by power button / cover / RTC from `wakesrc N` and `resumed N`
  - battery.tsv's line (`cyberslate-host battlog-line`): BT LIGHT IDLE_s HOLD (Kobo 0..100 brightness linear map)
  - monthly log rotation (`logs/YYYY-MM/`) and 8 MB touch.txt rotation
Usage: python3 -I tests/awake-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate
import drive

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(prefix="awake-")
ok = []
def check(n, g):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n)
def put(p, s):
    open(p, "w").write(s)

seed = f"{tmp}/seed"
shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
put(f"{seed}/config/startup.conf", "lock=none\n")
os.makedirs(f"{tmp}/batt")
for k, v in (("status", "Discharging"), ("capacity", "72"), ("charge_now", "753000"), ("current_now", "-21000")):
    put(f"{tmp}/batt/{k}", v + "\n")
os.makedirs(f"{tmp}/bl")
put(f"{tmp}/bl/max_brightness", "100\n")
pidf, stay, pub, light = f"{tmp}/kssh.pid", f"{tmp}/stay-on", f"{tmp}/awake", f"{tmp}/bl/brightness"
level = f"{tmp}/light"
env = {
    "CYBERSLATE_AWAKE_WATCH_S": "4",
    "CYBERSLATE_IDLE_SLEEP_S": "600",
    "CYBERSLATE_PAUSE_SLEEP_CMD": "true",
    "CYBERSLATE_SSH_PID": pidf,
    "CYBERSLATE_STAY_FILE": stay,
    "CYBERSLATE_BATT": f"{tmp}/batt",
    "CYBERSLATE_AWAKE_FILE": pub,
    "CYBERSLATE_BACKLIGHT": light,
    "CYBERSLATE_LIGHT_FILE": level,
}


def battline(s, since=None):
    e = dict(os.environ, CYBERSLATE_HOME=s.home, CYBERSLATE_DIR=drive.cs_dir(ROOT), **env)
    r = subprocess.run([host, "battlog-line"] + ([str(since)] if since is not None else []), env=e, capture_output=True, text=True)
    return r.stdout.splitlines()


def lines(s, has):
    return [l for l in s.logtext().splitlines() if has in l]


# ---- holds, watch, battery.tsv columns
put(pidf, f"{os.getpid()}\n")
put(stay, "on\n")
put(light, "0\n")
put(level, "12 24\n")
put(f"{tmp}/last-login", f"{int(time.time())}\n")
s = Slate("todo", host=host, env=env, seed=seed)
check("SSH and Stay on found at the start",
      s.logged("hold: SSH on (Stay on: a login 0 min ago (holds 30 min more); already as the app starts)")
      and s.logged("hold: Stay on on (sshd/stay-on is there"))
s.wait(7)
check("the watch: held by SSH", s.logged("awake: 0 min untouched, nothing playing: held by SSH"))
b = battline(s)
f = b[1].split() if len(b) > 1 else []
check("battery.tsv: 13 columns named, BT LIGHT IDLE_s HOLD after ASLEEP",
      b and b[0] == "# EPOCH CAP% CHARGE_mAh mA STATUS APP WIFI AUDIO ASLEEP BT LIGHT IDLE_s HOLD (battlog.c)" and len(f) == 13)
check("… BT -1, LIGHT 0 (sysfs 0), IDLE_s seconds untouched, HOLD SD",
      len(f) == 13 and f[9] == "-1" and f[10] == "0" and 7 <= int(f[11]) <= 13 and f[12] == "SD")
put(light, "100\n")
s.tap(300, 500)
s.wait(6)
f = battline(s)[1].split()
check("… a touch: IDLE_s from it; lit: LIGHT the level our app set (12)", 5 <= int(f[11]) <= 9 and f[10] == "12")
os.remove(level)
check("… lit and no level of ours: Kobo sysfs 100 -> 24", battline(s)[1].split()[10] == "24")
os.remove(pidf)
os.remove(stay)
s.wait(10)
check("SSH and Stay on gone: said, with how long",
      lines(s, "hold: SSH off (sshd stopped, after ") and lines(s, "hold: Stay on off (sshd/stay-on is gone, after "))
check("the watch: nothing holds it: sleeps in 10 min", s.logged("nothing playing: sleeps in 10 min"))
check("… HOLD -", battline(s)[1].split()[12] == "-")
put(f"{tmp}/batt/status", "Charging\n")
s.wait(6)
check("the charger: on", s.logged("hold: charger on (Charging at 72%)"))
put(f"{tmp}/batt/status", "Discharging\n")
s.wait(6)
check("the charger: off, after how long", lines(s, "hold: charger off (unplugged at 72%, after "))
s._line("radio 401 0 0 0")
s.wait(1.5)
check("Bluetooth on: said", s.logged("hold: Bluetooth on (nothing connected)") and battline(s)[1].split()[9] == "1")
s._line("radio 402 0 0 0")
s.wait(1.5)
check("… connected: BT 2", battline(s)[1].split()[9] == "2")
s._line("radio 400 0 0 0")
s.wait(1.5)
check("… off: said", lines(s, "hold: Bluetooth off (turned off, after ") and battline(s)[1].split()[9] == "0")

# ---- what woke it
s._line("power 1 0 0 0")
s.wait(1.5)
s._line("wakesrc 1 0 0 0")
s._line("power 0 0 0 0")
s.wait(2.5)
check("a wake, not suspended: the power button", s.logged("wake: by the power button (not suspended)"))
s._line("power 1 0 0 0")
s.wait(1.5)
s._line("resumed 4321 0 0 0")
s._line("wakesrc 6 0 0 0")
s._line("power 0 0 0 0")
s.wait(2.5)
check("a wake out of a suspend: the cover, seconds suspended",
      s.logged("wake: by the cover opened (resumed after 4321 s)"))
s._line("power 1 0 0 0")
s.wait(1.5)
s._line("resumed 3600 0 0 0")
s.wait(6)
check("an alarm's wake under the sleep screen: still asleep",
      s.logged("wake: by RTC / kernel resume (resumed after 3600 s; still asleep)"))
check("asleep: no watch line", not [l for l in lines(s, "awake: ") if "still asleep" in l])
s.close()

# ---- a job (Web Config), and the time untouched
s = Slate("webconfig", host=host, env=dict(env, CYBERSLATE_IDLE_SLEEP_S="5"), seed=seed)
s.wait(9)
check("a job (keep_awake asked, no touch): said, watch names it, HOLD J",
      s.logged("hold: job on (keep_awake asked, webconfig in front)")
      and s.logged("nothing playing: held by job")
      and "J" in battline(s)[1].split()[12])
s.close()
s = Slate("todo", host=host, env=dict(env, CYBERSLATE_IDLE_SLEEP_S="5"), seed=seed)
s.wait(9)
check("past the limit: standby asked for, never a sleep",
      s.logged("awake: untouched 5 s: standby") and not s.logged("the slate sleeps"))
s.close()

# ---- Stay on with a login two hours old holds nothing; a login live now (a child of sshd's listener) does
put(pidf, f"{os.getpid()}\n")
put(stay, "on\n")
put(f"{tmp}/last-login", f"{int(time.time()) - 7200}\n")
s = Slate("todo", host=host, env=dict(env, CYBERSLATE_PROC=f"{tmp}/proc"), seed=seed)
s.wait(7)
check("Stay on, the last login 2 h ago: SSH holds nothing", not lines(s, "hold: SSH on"))
s.close()
os.makedirs(f"{tmp}/proc/4242")
put(f"{tmp}/proc/4242/stat", f"4242 (sshd: root@notty) S {os.getpid()} 4242 4242 0 -1\n")
s = Slate("todo", host=host, env=dict(env, CYBERSLATE_PROC=f"{tmp}/proc"), seed=seed)
s.wait(7)
check("a login live now: seen, written down, and SSH holds",
      lines(s, "hold: SSH on (Stay on: a login 0 min ago") and int(open(f"{tmp}/last-login").read()) > time.time() - 60)
s.close()
os.remove(pidf), os.remove(stay)

# ---- the lock
import hashlib as _hashlib
_sec = f"{seed}/.sec-lock"
os.makedirs(_sec, exist_ok=True)
put(f"{_sec}/unlock-pattern", "abc123 " + _hashlib.sha256(b"abc123:0367").hexdigest() + "\n")
put(f"{seed}/config/startup.conf", "lock=pattern\n")
s = Slate("todo", host=host, env=dict(env, CYBERSLATE_SECRETS=_sec), seed=seed)
s._line("power 1 0 0 0")
s.wait(2.5)
check("the lock armed at the sleep: said, HOLD L", s.logged("hold: lock on (armed for the sleep)") and "L" in battline(s)[1].split()[12])
s.close()
os.remove(f"{_sec}/unlock-pattern")
b = battline(s)
check("our app not up: IDLE_s -1, BT -1", len(b) > 1 and b[1].split()[9] == "-1" and b[1].split()[11] == "-1")

# ---- monthly log rotation & 8 MB touch.txt rotation
put(f"{seed}/config/startup.conf", "lock=none\n")
now = time.localtime()
last = f"{now.tm_year - (now.tm_mon == 1):04d}-{(now.tm_mon + 10) % 12 + 1:02d}"
t0 = int(time.time()) - 40 * 86400
L = f"{seed}/logs"
os.makedirs(f"{L}/wake-syslog", exist_ok=True)
put(f"{L}/.month", last + "\n")
put(f"{L}/cyberslate.txt", "an old line\n")
put(f"{L}/sleep.txt", "an old sleep\n")
put(f"{L}/wake-syslog/20261031-070000.txt", "syslog\n")
put(f"{L}/battery.tsv.1", "# EPOCH CAP% CHARGE_mAh mA STATUS APP WIFI AUDIO ASLEEP (battlog.c)\n" + f"{t0} 90 940 20 D apps 0 0 0\n")
put(f"{L}/battery.tsv", f"{t0 + 60} 90 940 21 D apps 0 0 0\n" + f"{t0 + 120} 90 939 21 D apps 0 0 0 1 6 40 S\n")
put(f"{L}/touch.txt", "x" * (8 * 1024 * 1024 + 10))
put(f"{seed}/touchlog", "")
s = Slate("todo", host=host, env=env, seed=seed)
s.wait(3)
H = f"{s.home}/logs"
check("a new month: last month's files in logs/" + last,
      all(os.path.exists(f"{H}/{last}/{n}") for n in ("cyberslate.txt", "sleep.txt", "battery.tsv", "touch.txt", "wake-syslog/20261031-070000.txt"))
      and open(f"{H}/{last}/cyberslate.txt").read() == "an old line\n"
      and open(f"{H}/.month").read().strip() == time.strftime("%Y-%m", now))
check("… battery.tsv.1 stays, the new cyberslate.txt says what moved",
      os.path.exists(f"{H}/battery.tsv.1")
      and s.logged(f"logs: {last}'s moved to logs/{last} (")
      and "an old line" not in s.logtext())
check("… the touch recorder records again (a new touch.txt)",
      os.path.exists(f"{H}/touch.txt") and os.path.getsize(f"{H}/touch.txt") < 1024 * 1024 and not s.logged("not recording"))
put(f"{H}/battery.tsv", f"{t0 + 86400} 88 920 19 D apps 0 0 0 0 6 12 -\n")
b = battline(s, 0)
check("… read back: the month's, battery.tsv.1, battery.tsv, by time", b and b[-1] == f"loaded 4 rows {t0}..{t0 + 86400}")
home2 = f"{tmp}/home2"
shutil.copytree(s.home, home2)
s.close()
put(f"{home2}/logs/touch.txt", "x" * (8 * 1024 * 1024 + 10))
s = Slate("todo", host=host, env=env, seed=home2)
s.wait(3)
rot1 = len(lines(s, "the full one is touch.txt.1 now"))
rotated_ok = (
    rot1 == 1
    and os.path.exists(f"{s.home}/logs/touch.txt.1")
    and os.path.getsize(f"{s.home}/logs/touch.txt.1") > 8 * 1024 * 1024
    and os.path.exists(f"{s.home}/logs/touch.txt")
    and os.path.getsize(f"{s.home}/logs/touch.txt") < 1024 * 1024
)
shutil.rmtree(home2)
shutil.copytree(s.home, home2)
s.close()
s = Slate("todo", host=host, env=env, seed=home2)
s.wait(3)
rot2 = len(lines(s, "the full one is touch.txt.1 now"))
s.close()
check("touch.txt at 8 MB: rotates to touch.txt.1 once, new touch.txt starts small", rotated_ok and rot2 == 1)

shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
