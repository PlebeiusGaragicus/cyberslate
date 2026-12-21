#!/usr/bin/env python3
"""power-report.py — when the Kindle Basic 2024 was awake, why, and what was odd about it, from its own logs.
Extends tools/kindle/battery-report.py's day table with session, radio, and oddity analysis.

    python3 -I tools/kindle/power-report.py --ssh HOST [--days N] [--oddities] [--save DIR]   (fetches with tools/kssh)
    python3 -I tools/kindle/power-report.py --dir DIR  [--days N] [--oddities]
    more: --limit MIN (the untouched limit, when the logs don't say it; 10), --tz NAME (America/Los_Angeles)

--days N (3): the last N days of the logs, from the midnight that starts them. --oddities: only that list.
--save DIR keeps what --ssh fetched (else a temp dir, named in the first line). Exit status 0 when a report was
written, whatever it found (2: no logs, or bad usage); the last line is "N oddities".

DIR holds the Kindle's /mnt/us/cyberslate/logs files apps.txt, battery.tsv, sleep.txt, wakes.txt, and sshd's ssh.txt
(/mnt/us/sshd/ssh.txt) as DIR/sshd/ssh.txt (--ssh puts it there) or DIR/ssh.txt. Each is read as DIR/YYYY-MM/NAME
(old months, oldest first), then NAME.1, then NAME. "apps.txt" here is every log of our app's own process: the app
logs to logs/NAME.txt of the name it was started as, apps.txt from Apps and podcasts.txt (audiobooks.txt …) when a
deploy or the headphones' Play brought a player back by itself; all of them are read as one (--ssh fetches every
logs/*.txt but touch.txt), and a quoted line names its file.

battery.tsv (battlog.c, a line a minute while not suspended):
    EPOCH CAP% CHARGE_mAh mA STATUS APP WIFI AUDIO ASLEEP [BT LIGHT IDLE_s HOLD]
the last four optional columns: BT 0 off / 1 on, nothing connected / 2 connected; LIGHT 0-24; IDLE_s
seconds since the last touch (-1 unknown); HOLD letters P playing, J a job, S SSH, D Stay on, K stay_awake_while,
L the lock ("-" none). Nine-column lines written before those columns existed are still read. apps.txt lines this reads:
"power 1: …" / "power 0: …" (asleep / awake), "…: the Kindle sleeps" and "lock: … back to sleep" (who asked), "wifi: …"
(wifi_need.c, wifi.c), and, when present, "awake: N min untouched, nothing playing: held by … | sleeps in M min",
"hold: NAME on (why)" / "hold: NAME off (why, after DURATION)", "wake: by WHAT (raw)".

Sections: 1 awake sessions · 2 days · 3 Wi-Fi by need · 4 Bluetooth · 5 ODDITIES ·
what these logs could not tell. The oddities and what each keys on:
  awake untouched past the limit     an awake stretch with no touch and nothing playing longer than the limit + 2 min
                                     (touches: IDLE_s; without it, the lines of apps.txt a hand leaves: open …, power
                                     button, lock: a touch, light … back up, headphone button; page turns leave none).
                                     The limit: the sleep setting as "awake: … sleeps in M min" gives it away, else
                                     --limit, else 10 min. Not judged: minutes with Amazon's screens in front and our
                                     app not up (APP kindle: no touch is seen, the sleep is powerd's), minutes after
                                     a process's "exit" with no line of ours since (its log isn't in DIR), and
                                     stretches with no line of battery.tsv (not shown to be running)
  a wake within 10 s of a sleep      "power 0" at most 10 s after "power 1"
  a wake with no power 0             "wake: power 0 never came"
  a radio on asleep                  a battery.tsv line with ASLEEP 1 and WIFI 1 (or BT 1/2) more than 130 s into the
                                     sleep; "wifi: radio on" / "wifi: on (" / "bluetooth: on" / "hold: Bluetooth on"
                                     between power 1 and power 0 (the sleep screen's own syncs are left out)
  the light on asleep                ASLEEP 1 and LIGHT > 0 more than 30 s into the sleep
  a hold older than a day            on through 24 h of the Kindle not suspended (battery.tsv has a line a minute then;
                                     a hold that waits out a sleep, as the lock does, hasn't aged): "hold: NAME on" to its
                                     off (or none), a HOLD letter in every line, SSH on in ssh.txt; not Stay on (next), not
                                     the charger
  a sleep asked that did not come    "…: the Kindle sleeps" / "back to sleep" with no "power 1" within 30 s
  Stay on set with no login for 24 h ssh.txt: Stay on on, and no line naming a login for 24 h
The gauge counts in 1 mAh steps and now and then corrects itself by tens of mAh in a minute: those minutes are left
out of the mAh; a session's mA is the mean of its lines' mA column.
"""
import bisect, collections, datetime, io, os, re, subprocess, sys, tarfile, tempfile, time, zoneinfo

TZ = zoneinfo.ZoneInfo("America/Los_Angeles")
GAP = 20 * 60          # a gap this long between battery lines = a real sleep (battery-report's)
AWAKE_MAX = 5 * 60     # a gap this short = not suspended (battlog writes every 60 s)
JUMP = 8               # mAh in one awake step: a gauge correction, not a drain
LIMIT = 10 * 60        # untouched and silent this long = it should have slept (the one setting's default)
SLACK = 120            # … and this much more before it's an oddity (a line a minute, a tick a second)
RADIO_OFF_S = 130      # asleep this long, the radios are off (shell.c: 100 s, the cut itself a few more)
LIGHT_OFF_S = 30
NAP_S = 10
ASK_S = 30
DAY = 86400
NOT_APPS = {"sleep.txt", "wakes.txt", "touch.txt", "watch.txt", "shot.txt", "ssh.txt", "unattended.txt", "deploy.txt"}
STARTED = re.compile(r"\S+ start \(pid ")   # ("apps start (pid …": shell.c, each process of ours as it starts)
EXITED = re.compile(r"\S+ exit -?\d+$")
LETTERS = {"P": "playing", "J": "job", "S": "SSH", "D": "Stay on", "K": "stay-awake", "L": "lock"}
KINDS = ("awake untouched past the limit", "a wake within 10 s of a sleep", "a wake with no power 0",
         "a radio on asleep", "the light on asleep", "a hold older than a day", "a sleep asked that did not come",
         "Stay on set with no login for 24 h")
# what a hand leaves in apps.txt (no IDLE_s): a screen opened, the button, the lock, the light back up, a headphone button
HAND = re.compile(r"^(open (?!lock$|sleep|today$)|apps: |today: open|(\w+: )?power button(?!: (powerd's again|ours))|lock: (a touch|unlocked)|"
                  r"light: .*back up to|light \d|.*headphone button \d|.*\bslid to\b|status: (ssh|Wi-Fi|Today)|"
                  r"wifi: on \((tapped|you)\)|bluetooth: (connect|disconnect|pair|searching)|vibe code: )")
ASKED = re.compile(r"(: the Kindle sleeps|back to sleep)$")
LOGIN = re.compile(r"(?i)auth succeeded|logged in|\blogin\b")
NO_LOGIN = re.compile(r"(?i)no (ssh )?login")


# ---- reading ---------------------------------------------------------------------------------------------------
class Row:
    __slots__ = ("t", "cap", "mah", "ma", "st", "app", "wifi", "audio", "asleep", "bt", "light", "idle", "hold", "raw")


Ev = collections.namedtuple("Ev", "t text src raw")
_hours = {}


def stamp(line):
    """the epoch of a line's "YYYY-MM-DD HH:MM:SS" (the Kindle's local time); None without one"""
    if len(line) < 20 or line[4] != "-" or line[10] != " " or line[13] != ":" or line[16] != ":": return None
    k = line[:13]
    b = _hours.get(k)
    if b is None:
        try: b = datetime.datetime.strptime(k, "%Y-%m-%d %H").replace(tzinfo=TZ).timestamp()
        except ValueError: return None
        _hours[k] = b
    try: return b + int(line[14:16]) * 60 + int(line[17:19])
    except ValueError: return None


def forms(d, name, month0=""):
    """the files of one log, oldest first: DIR/YYYY-MM/NAME (from month0 on), NAME.1, NAME"""
    out = []
    try: subs = sorted(x for x in os.listdir(d) if re.fullmatch(r"\d{4}-\d\d", x) and x >= month0)
    except OSError: subs = []
    for m in subs: out += [os.path.join(d, m, name + ".1"), os.path.join(d, m, name)]
    out += [os.path.join(d, name + ".1"), os.path.join(d, name)]
    return [p for p in out if os.path.isfile(p)]


def load_text(d, name, month0="", src=None):
    out, year = [], None
    for p in forms(d, name, month0):
        for line in open(p, errors="replace"):
            line = line.rstrip("\n")
            t = stamp(line)
            if t is not None:
                year = line[:4]
                out.append(Ev(t, line[20:].strip(), src or name, line))
                continue
            m = re.match(r"\[\d+\] (\w{3} +\d+ \d\d:\d\d:\d\d) (.*)", line)   # (dropbear's own lines, if it logs here)
            if m and year:
                try: t = datetime.datetime.strptime(year + " " + m.group(1), "%Y %b %d %H:%M:%S").replace(tzinfo=TZ).timestamp()
                except ValueError: continue
                out.append(Ev(t, m.group(2), src or name, line))
    out.sort(key=lambda e: e.t)
    return out


def app_logs(d, month0=""):
    """the names of our app's own logs in D: apps.txt, and NAME.txt of a process started as NAME (the player brought
    back by a deploy or by the headphones' Play logs to podcasts.txt): the files with a start or a power line"""
    names = set()
    try: subs = [""] + sorted(x for x in os.listdir(d) if re.fullmatch(r"\d{4}-\d\d", x) and x >= month0)
    except OSError: subs = []
    for sub in subs:
        for x in os.listdir(os.path.join(d, sub)):
            base = x[:-2] if x.endswith(".1") else x
            if base.endswith(".txt") and base not in NOT_APPS: names.add(base)
    out = []
    for n in sorted(names, key=lambda n: (n != "apps.txt", n)):
        for p in forms(d, n, month0):
            with open(p, errors="replace") as f: text = f.read()
            if n == "apps.txt" or " start (pid " in text or " power 1: " in text or " power 0: " in text:
                out.append(n)
                break
    return out


def load_rows(d, month0=""):
    rows = []
    for p in forms(d, "battery.tsv", month0):
        for line in open(p, errors="replace"):
            f = line.split()
            if len(f) < 9 or line.startswith("#"): continue
            r = Row()
            try:
                r.t, r.cap, r.mah, r.ma, r.st, r.app = int(f[0]), int(f[1]), int(f[2]), int(f[3]), f[4], f[5]
                r.wifi, r.audio, r.asleep = f[6] == "1", f[7] == "1", f[8] == "1"
            except ValueError:
                continue
            r.bt = r.light = r.idle = r.hold = None
            if len(f) >= 13:
                try:
                    bt, light, idle = int(f[9]), int(f[10]), int(f[11])
                    r.bt = bt if bt >= 0 else None          # (-1: not known, our app not up)
                    r.light = light if light >= 0 else None
                    r.idle = idle if idle >= 0 else None
                    r.hold = "" if f[12] == "-" else f[12]
                except ValueError:
                    r.bt = r.light = r.idle = r.hold = None
            r.raw = line.rstrip("\n")
            rows.append(r)
    rows.sort(key=lambda r: r.t)
    return rows


def fetch(host, out, days):
    """the logs over tools/kssh, one tar: logs/*.txt (not the touch recorder's), battery.tsv, their .1 and the months'
    folders as far back as the report (and a month more) needs, sshd/ssh.txt"""
    kssh = os.environ.get("POWER_REPORT_KSSH") or os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "kssh")   # (the test's stand-in)
    now = datetime.datetime.now(TZ)
    months, m = [], (now - datetime.timedelta(days=days + 32)).replace(day=1)
    while (m.year, m.month) <= (now.year, now.month + 1 if now.month < 12 else 12):
        months.append(m.strftime("%Y-%m"))
        m = (m + datetime.timedelta(days=32)).replace(day=1)
    pats = []
    for sub in [""] + [mo + "/" for mo in months]:
        pats += [f"cyberslate/logs/{sub}*.txt", f"cyberslate/logs/{sub}*.txt.1", f"cyberslate/logs/{sub}battery.tsv", f"cyberslate/logs/{sub}battery.tsv.1"]
    pats += ["sshd/ssh.txt", "sshd/ssh.txt.1"]
    cmd = "cd /mnt/us && tar -cf - $(ls -d " + " ".join(pats) + " 2>/dev/null | grep -v '/touch\\.txt')"
    for attempt in range(3):
        r = subprocess.run([kssh, host, cmd], stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
        if r.returncode == 0 and len(r.stdout) > 1024: break
        if attempt < 2: time.sleep(5)
    else:
        sys.stderr.write(f"power-report: nothing from {host} over tools/kssh ({r.stderr.decode(errors='replace').strip()[:200]})\n")
        return False
    ours = re.compile(r"(?:\./)?cyberslate/logs/((?:\d{4}-\d\d/)?(?:[\w+-][\w.+-]*\.txt|battery\.tsv)(?:\.1)?)$")
    with tarfile.open(fileobj=io.BytesIO(r.stdout)) as tf:
        for mem in tf:
            m = ours.match(mem.name)
            dst = m.group(1) if m else mem.name[2:] if mem.name.startswith("./") else mem.name
            if not mem.isfile() or not (m or dst in ("sshd/ssh.txt", "sshd/ssh.txt.1")): continue   # (only these names, as plain files)
            p = os.path.join(out, dst)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "wb") as f: f.write(tf.extractfile(mem).read())
    return True


# ---- small things ----------------------------------------------------------------------------------------------
def at(t, f="%m-%d %H:%M:%S"): return datetime.datetime.fromtimestamp(t, TZ).strftime(f)
def clock(t): return at(t, "%H:%M:%S")
def full(t): return at(t, "%Y-%m-%d %H:%M:%S")
def day_of(t): return at(t, "%Y-%m-%d %a")


def span(s):
    s = max(0, s)
    if s < 90: return f"{s:.0f} s"
    if s < 3600: return f"{s / 60:.1f} min"
    if s < 2 * DAY: return f"{int(s // 3600)} h {int(s % 3600 // 60):02d}"
    return f"{s / DAY:.1f} d"


def mins(s): return f"{s / 60:.0f}"


def next_midnight(t):
    d = datetime.datetime.fromtimestamp(t, TZ) + datetime.timedelta(days=1)   # (wall-clock arithmetic: the next day, whatever DST does)
    return d.replace(hour=0, minute=0, second=0, microsecond=0).timestamp()


def parse_dur(s):
    """ "2 h 05", "26 h", "1 d 3 h", "45 s", "12 min" -> seconds (0 when it says none) """
    k = dict(d=DAY, h=3600, min=60, m=60, s=1)
    return sum(float(n) * k[u] for n, u in re.findall(r"(\d+(?:\.\d+)?)\s*(d|h|min|m|s)\b", s))


def between(evs, ts, a, b):
    """the events with a <= t <= b (ts: their times, sorted)"""
    return evs[bisect.bisect_left(ts, a):bisect.bisect_right(ts, b)]


def overlap(a, b, ivs):
    return sum(max(0, min(b, y if y is not None else b) - max(a, x)) for x, y in ivs)


def running(L, a, b):
    """the seconds of a..b the Kindle was not suspended: battery.tsv has a line a minute then (a gap of 5+ min between
    two: suspended, or off); where it has no lines at all, the time outside apps.txt's power 1 → power 0"""
    ts = L.rows_t
    if b <= a: return 0
    if not ts or b < ts[0] or a > ts[-1] + AWAKE_MAX:
        return max(0, (b - a) - overlap(a, b, [(x, y) for x, y, _ in L.naps]))
    i, j = bisect.bisect_left(ts, a), bisect.bisect_right(ts, b) - 1
    if j < i: return b - a if 0 < i < len(ts) and ts[i] - ts[i - 1] <= AWAKE_MAX else min(b - a, 60)   # (between two lines)
    s = L.run_cum[j] - L.run_cum[i]
    s += ts[i] - a if i > 0 and ts[i] - ts[i - 1] <= AWAKE_MAX else min(ts[i] - a, 60)
    s += b - ts[j] if j + 1 < len(ts) and ts[j + 1] - ts[j] <= AWAKE_MAX else min(b - ts[j], 60)
    return s


class Logs: pass


# ---- what the logs say -----------------------------------------------------------------------------------------
def read_logs(d, days):
    L = Logs()
    # the newest line decides the window; old months are read from a month before it
    newest = 0
    for n in ("battery.tsv", "apps.txt"):
        for p in forms(d, n)[-1:]:
            with open(p, "rb") as f:
                f.seek(max(0, os.path.getsize(p) - 4096))
                for line in f.read().decode(errors="replace").splitlines():
                    t = stamp(line)
                    if t is None and line[:10].isdigit(): t = int(line[:10])
                    if t: newest = max(newest, t)
    month0 = at(newest - (days + 32) * DAY, "%Y-%m") if newest else ""
    L.rows = load_rows(d, month0)
    L.app_names = app_logs(d, month0)
    L.apps = sorted((e for n in L.app_names for e in load_text(d, n, month0)), key=lambda e: e.t)
    L.sleep, L.wakes = load_text(d, "sleep.txt", month0), load_text(d, "wakes.txt", month0)
    sd = os.path.join(d, "sshd")
    L.ssh = load_text(sd if os.path.isdir(sd) else d, "ssh.txt", "", "ssh.txt")   # (all of it: Stay on can be old)
    L.apps_t, L.sleep_t, L.ssh_t = [e.t for e in L.apps], [e.t for e in L.sleep], [e.t for e in L.ssh]
    L.rows_t = [r.t for r in L.rows]
    L.run_cum = [0]
    for x, y in zip(L.rows_t, L.rows_t[1:]): L.run_cum.append(L.run_cum[-1] + (y - x if y - x <= AWAKE_MAX else 0))
    L.end = max([r.t for r in L.rows[-1:]] + [e.t for e in L.apps[-1:]] + [0])
    L.cols = any(r.hold is not None for r in L.rows)
    return L


def find_naps(L):
    """the sleeps apps.txt saw: [(power 1, power 0 or None, seen)]; seen 0: a power 0 with no power 1 before it"""
    naps, cur, closing, prev = [], None, False, None
    for e in L.apps:
        s = e.text
        if s.startswith("power 1:"):
            if cur is None: cur, closing = e.t, "saving and closing" in s
        elif s.startswith(("power 0:", "wake: power 0 never came", "awake (")) or (closing and STARTED.match(s)):
            if cur is not None: naps.append((cur, e.t, 1)); cur = None
            elif prev is not None and e.t - prev > AWAKE_MAX: naps.append((prev, e.t, 0))   # (a sleep nobody logged)
        prev = e.t
    if cur is not None: naps.append((cur, None, 1))
    return naps


class Session: pass


def find_sessions(L, naps):
    """awake stretches: between apps.txt's power 0 and power 1; where it has none, runs of awake battery lines"""
    raw = []
    if L.apps:
        prev = L.apps[0].t
        for p1, p0, seen in naps:
            if p1 > prev: raw.append((prev, p1, "asleep" if seen else "unseen"))
            prev = p0
            if p0 is None: break
        if prev is not None and L.end > prev: raw.append((prev, L.end, "open"))
    # a hole in both logs inside one: off, restarted or asleep unseen
    cut = []
    for a, b, how in raw:
        if not L.rows or a < L.rows[0].t or b > L.rows[-1].t + AWAKE_MAX:   # (no battery lines there: apps.txt alone has such holes)
            cut.append((a, b, how))
            continue
        ts = sorted([e.t for e in between(L.apps, L.apps_t, a, b)] + [b] +   # (a line with ASLEEP 1 isn't awake: the sleep screen is up)
                    [t for r in between(L.rows, L.rows_t, a, b) if not r.asleep for t in (max(a, r.t - 60), r.t)])
        s0, last = a, a
        def piece(x, y, h):
            if h == "stopped" and not between(L.apps, L.apps_t, x, y): h = "rows"
            if y > x: cut.append((x, y, h))
        for t in ts:
            if t - last > AWAKE_MAX:
                piece(s0, last, "stopped")
                s0 = t
            last = t
        piece(s0, b, how)
    # battery lines awake outside all of those
    starts = [c[0] for c in cut]
    run = []
    def covered(t):
        i = bisect.bisect_right(starts, t + 90) - 1
        return i >= 0 and cut[i][1] + 90 >= t
    loose = [r for r in L.rows if not r.asleep and not covered(r.t)]
    for r in loose + [None]:
        if run and (r is None or r.t - run[-1].t > AWAKE_MAX):
            cut.append((run[0].t - 60, run[-1].t, "rows"))
            run = []
        if r: run.append(r)
    cut.sort()
    out = []
    for a, b, how in cut:
        S = Session()
        S.a, S.b, S.how = a, b, how
        S.rows = [r for r in between(L.rows, L.rows_t, a + 30, b + 29)]   # (a line tells of the minute before it)
        out.append(S)
    return out


def hold_intervals(L):
    """{NAME: [(on, off or None, why on, why off)]} from apps.txt's "hold:" lines"""
    H, open_ = collections.defaultdict(list), {}
    for e in L.apps:
        m = re.match(r"hold: (.+?) (on|off)(?: \((.*)\))?$", e.text)
        if not m: continue
        name, what, why = m.group(1), m.group(2), m.group(3) or ""
        if what == "on":
            if name not in open_: open_[name] = (e.t, why)
        elif name in open_:
            a, w = open_.pop(name)
            H[name].append((a, e.t, w, why))
        else:
            d = parse_dur(why.split("after")[-1]) if "after" in why else 0
            if d: H[name].append((e.t - d, e.t, "", why))
    for name, (a, w) in open_.items(): H[name].append((a, None, w, ""))
    return H


def ssh_intervals(L):
    out, cur = [], None
    for e in L.ssh:
        if e.text.startswith("SSH on "):
            if cur is None: cur = e.t
        elif "SSH stopped" in e.text or ": SSH off" in e.text:
            if cur is not None: out.append((cur, e.t)); cur = None
    if cur is not None: out.append((cur, None))
    return out


def stay_on(L):
    """Stay on (the file /mnt/us/sshd/stay-on) as the logs saw it: [(t, on, line)], then [(set, off or None)]"""
    obs = []
    for e in L.ssh:
        s = e.text
        if "Stays awake and stays on" in s or re.search(r"Stay on (switched ON|set\b)", s): obs.append((e.t, 1, e))
        elif s.startswith("SSH on ") or re.search(r"(?i)Stay on.*\b(switched off|off by itself|removed|ended|taken off)\b", s): obs.append((e.t, 0, e))
    for e in L.sleep:
        s = e.text
        if "SSH back on (Stay on" in s or "SSH not back (Stay on" in s: obs.append((e.t, 1, e))
        elif "SSH back on (" in s: obs.append((e.t, 0, e))
    for e in L.apps:
        s = e.text
        if s in ("ssh: stay on: on",) or s.startswith("hold: Stay on on"): obs.append((e.t, 1, e))
        elif s in ("ssh: stay on: off",) or s.startswith("hold: Stay on off"): obs.append((e.t, 0, e))
    for r in L.rows:
        if r.hold and "D" in r.hold: obs.append((r.t, 1, Ev(r.t, r.raw, "battery.tsv", r.raw)))
    obs.sort(key=lambda o: o[0])
    ivs, cur = [], None
    for t, on, e in obs:
        if on and cur is None: cur = (t, e)
        elif not on and cur is not None: ivs.append((cur[0], t, cur[1], e)); cur = None
    if cur is not None: ivs.append((cur[0], None, cur[1], None))
    return obs, ivs


def sync_windows(L):
    """when the sleep screen's own sync had Wi-Fi on while asleep (designed)"""
    return [(e.t - 20, e.t + 150) for e in L.sleep if "a sync, then" in e.text or e.text.startswith("sleep: sync:")]


def in_any(t, ivs): return any(a <= t <= (b if b is not None else t) for a, b in ivs)


def classify(L):
    """each battery line: its minute's length, and touched / playing / idle / unknown (when awake). unknown, only
    without IDLE_s: Amazon's screens in front with our app not up (APP "kindle": nothing of ours sees a touch there,
    and the sleep is powerd's own), or after a process's "exit" line with no line of ours since (its log isn't here)"""
    hand = [e for e in L.apps if HAND.match(e.text)]
    # an "awake: N min untouched" line says more than a guess from the lines around it
    said = [(e.t - int(m.group(1)) * 60 + 1, e.t) for e in L.apps for m in [re.match(r"awake: (\d+) min untouched", e.text)] if m]
    if said: hand = [e for e in hand if not in_any(e.t, said)]
    L.hand, L.hand_t = hand, [e.t for e in hand]
    # from a process's "exit" line to the next "start" of any: nothing of ours logged (not up, or its log isn't in DIR)
    dark, gone = [], None
    for e in L.apps + [Ev(L.end + 1, "x start (pid ", "", "")]:
        if EXITED.match(e.text): gone = e.t
        elif STARTED.match(e.text):
            if gone is not None and e.t - gone > AWAKE_MAX: dark.append((gone, e.t))
            gone = None
    dark_t = [x for x, _ in dark]
    def unseen(r):
        if r.idle is not None: return False
        i = bisect.bisect_right(dark_t, r.t) - 1
        return r.app == "kindle" or (i >= 0 and r.t < dark[i][1])
    prev = None
    for r in L.rows:
        g = r.t - prev.t if prev else 60
        r_dur = g if 0 < g <= 90 else 60
        playing = r.audio or bool(r.hold and "P" in r.hold)
        if r.idle is not None: touched = r.idle < r_dur
        else: touched = bisect.bisect_right(L.hand_t, r.t) > bisect.bisect_right(L.hand_t, r.t - r_dur)
        r_step = prev.mah - r.mah if prev and g <= AWAKE_MAX and prev.st == "D" and r.st == "D" else None
        L.info[r.t] = (r_dur, "touched" if touched else "playing" if playing else "unknown" if unseen(r) else "idle", playing,
                       r_step if r_step is not None and abs(r_step) <= JUMP else None)
        prev = r


def limit_at(L, t, default):
    """the sleep setting as the logs say it ("awake: N min untouched …: sleeps in M min" = N + M), else the default"""
    best = None
    for tt, lim in L.limits:
        if tt <= t + 1800: best = lim
        else: break
    return best or default


def study(L, S, naps, default_limit):
    """one session's numbers"""
    S.len = S.b - S.a
    S.apps = collections.Counter()
    S.kind = collections.Counter()
    S.wifi = S.bt1 = S.bt2 = S.chg = 0
    S.holds = collections.Counter()
    S.mah, ma_sum, ma_s = 0, 0, 0
    S.has_bt = any(r.bt is not None for r in S.rows)
    for r in S.rows:
        d, kind, playing, step = L.info[r.t]
        S.apps[r.app] += d
        S.kind[kind] += d
        if r.wifi: S.wifi += d
        if r.bt == 1: S.bt1 += d
        elif r.bt == 2: S.bt2 += d
        for c in r.hold or "": S.holds[c] += d
        if r.st != "D": S.chg += d
        else:
            ma_sum += r.ma * d; ma_s += d
            if step is not None: S.mah += step
    S.ma = ma_sum / ma_s if ma_s else None
    # touches: IDLE_s when most lines have it, else apps.txt's hand lines
    known = [r for r in S.rows if r.idle is not None]
    S.by_idle = len(known) * 2 >= len(S.rows) > 0
    if S.by_idle: marks = sorted({max(S.a, r.t - r.idle) for r in known if r.t - r.idle <= S.b})
    else: marks = [e.t for e in between(L.hand, L.hand_t, S.a, S.b)]
    cuts = [(m, m) for m in marks] + [(max(S.a, r.t - L.info[r.t][0]), min(S.b, r.t)) for r in S.rows if L.info[r.t][2] or L.info[r.t][1] == "unknown"]
    cuts.sort()
    S.stretches, cur = [], S.a
    for a, b in cuts:
        if a > cur: S.stretches.append((cur, a))
        cur = max(cur, b)
    if S.b > cur: S.stretches.append((cur, S.b))
    S.longest = max(S.stretches, key=lambda x: x[1] - x[0]) if S.stretches else None
    # how it began
    S.woke = ""
    w = [e for e in between(L.apps, L.apps_t, S.a - 5, S.a + 5) if e.text.startswith("wake: by ")]
    if w: S.woke = w[-1].text[6:]
    elif any("the press that woke it" in e.text for e in between(L.apps, L.apps_t, S.a - 3, S.a + 3)): S.woke = "the button (\"the press that woke it\")"
    elif any(e.text.startswith("wake: power 0 never came") for e in between(L.apps, L.apps_t, S.a, S.a)): S.woke = "? (power 0 never came)"
    S.slept = next((p0 - p1 for p1, p0, seen in naps if p0 == S.a and seen), None)
    # how it ended
    S.asked = None
    if S.how == "asleep":
        asks = [e for e in between(L.apps, L.apps_t, S.b - ASK_S, S.b + 1) if ASKED.search(e.text)]
        S.asked = asks[-1] if asks else None
        S.end = S.asked.text if S.asked else "power 1 with no line of ours asking (powerd's own: its button or its timer)"
    elif S.how == "unseen": S.end = "no power 1 line; a power 0 came later (asleep unseen)"
    elif S.how == "stopped": S.end = "the logs stop here (off, a restart, or asleep unseen)"
    elif S.how == "rows": S.end = "battery.tsv only: no line of our app's then (not up, or its log isn't here)"
    else: S.end = "still awake at the end of the logs"
    S.limit = limit_at(L, S.b, default_limit)


def screen_at(L, t, not_before):
    """the screen last opened at or before t (a pop back to the one under it leaves no line): (name, when)"""
    i = bisect.bisect_right(L.open_t, t) - 1
    while i >= 0 and L.opens[i].text[5:] in ("lock", "status", "power_menu"): i -= 1
    return (L.opens[i].text[5:], L.opens[i].t) if i >= 0 and L.opens[i].t >= not_before else ("?", None)


def held_then(L, a, b):
    """what the logs name as holding the Kindle awake over a..b, and the lines that say so"""
    names, ev = [], []
    said = [e for e in between(L.apps, L.apps_t, a, b + 60) if e.text.startswith("awake: ") and "held by " in e.text]
    for e in said:
        for n in e.text.split("held by ", 1)[1].split(","):
            n = n.strip()
            if n and not n.startswith("nothing known") and n not in names: names.append(n)
    if said: ev.append(said[-1])
    rows = [r for r in between(L.rows, L.rows_t, a + 30, b + 29) if r.hold is not None]
    if rows:
        c = collections.Counter(ch for r in rows for ch in r.hold if ch != "P")
        for ch, n in c.most_common():
            nm = LETTERS.get(ch, ch)
            if nm not in names: names.append(nm)
        if c: ev.append(Ev(rows[-1].t, "", "battery.tsv", rows[-1].raw))
    for nm, ivs in L.holds.items():
        if nm in ("playing", "Bluetooth", "charger"): continue   # (a radio or the charger doesn't keep it awake)
        if overlap(a, b, [(x, y) for x, y, _, _ in ivs]) > 60 and nm not in names: names.append(nm)
    if not rows:   # (9-column logs without HOLD: fall back to ssh.txt)
        if overlap(a, b, L.ssh_ivs) > 60 and "SSH" not in names:
            names.append("SSH")
            ev += [e for e in between(L.ssh, L.ssh_t, a - DAY, b) if e.text.startswith("SSH on ")][-1:]
        for x, y, e_on, _ in L.stay_ivs:
            if x <= b and (y is None or y >= a) and "Stay on" not in names:
                names.append("Stay on")
                last = [o[2] for o in L.stay_obs if o[1] and o[0] <= b]
                ev += last[-1:]
    return names, ev


# ---- the report ------------------------------------------------------------------------------------------------
def build_oddities(L, sessions, naps, since):
    odd = []
    def add(t, kind, text, lines): odd.append((t, kind, text, list(dict.fromkeys(x for x in lines if x))))
    def raw(e): return f"{e.src}: {e.raw}"
    def rrow(r): return f"battery.tsv: {r.raw}"
    # awake untouched past the limit
    for S in sessions:
        for a, b in S.stretches:
            if b - a <= S.limit + SLACK or b < since: continue
            scr, since_scr = screen_at(L, a + 1, S.a - DAY)
            names, ev = held_then(L, a, b)
            before = [e for e in between(L.hand, L.hand_t, S.a - 1, a)][-1:] if not S.by_idle else []
            after = [e for e in between(L.hand, L.hand_t, b, b)][:1] if not S.by_idle else []
            rows = [r for r in S.rows if a < r.t <= b + 29]
            if L.rows and not rows: continue   # (no line of battery.tsv in it: not shown to be running, apps.txt's holes alone)
            app = ", ".join(n for n, _ in collections.Counter(r.app for r in rows).most_common(2)) or "?"
            basis = "IDLE_s" if S.by_idle else "no touch column: by apps.txt's lines"
            scr_s = f", the last screen opened {scr} {at(since_scr) if since_scr < S.a else clock(since_scr)}" if since_scr else ""
            add(a, KINDS[0], f"{span(b - a)} untouched, nothing playing, to {clock(b)} (limit {S.limit // 60} min; {basis}); "
                f"in front {app}{scr_s}; held by {', '.join(names) if names else 'nothing the logs name'}; then: "
                f"{S.end if b >= S.b - 1 else (after[0].text if after else 'a touch or sound')}",
                [raw(e) for e in before] + [rrow(r) for r in rows[:1] + rows[-1:]] + [raw(e) for e in ev] + [raw(e) for e in after])
    # a wake within 10 s of a sleep
    for p1, p0, seen in naps:
        if not seen or p0 is None or p0 - p1 > NAP_S or p0 < since: continue
        ev = [e for e in between(L.apps, L.apps_t, p1 - 3, p0 + 1) if ASKED.search(e.text) or e.text.startswith(("power 1:", "power 0:", "wake: by", "power button"))]
        wk = [e for e in L.wakes if abs(e.t - p0) <= 2]
        add(p0, KINDS[1], f"awake again {p0 - p1:.0f} s after power 1 ({clock(p1)})", [raw(e) for e in ev + wk])
    # a wake with no power 0
    for e in L.apps:
        if e.t >= since and e.text.startswith("wake: power 0 never came"): add(e.t, KINDS[2], e.text, [raw(e)])
    # a radio on asleep, the light on asleep: battery lines with ASLEEP 1
    syncs = sync_windows(L)
    p1s = [n[0] for n in naps]
    def sleep_start(r, run0):
        i = bisect.bisect_right(p1s, r.t) - 1
        if i >= 0 and (naps[i][1] is None or r.t <= naps[i][1] + 60): return naps[i][0]
        return run0 - 60
    groups = collections.OrderedDict()   # (what, the sleep's start) -> lines
    run0, prev = None, None
    for r in L.rows:
        if not r.asleep: run0 = None; prev = r; continue
        if run0 is None or (prev and r.t - prev.t > AWAKE_MAX): run0 = r.t
        prev = r
        if r.t < since: continue
        s0 = sleep_start(r, run0)
        if r.t - s0 > RADIO_OFF_S:
            if r.wifi and not in_any(r.t, syncs): groups.setdefault(("Wi-Fi", s0), []).append(r)
            if r.bt: groups.setdefault(("Bluetooth", s0), []).append(r)
        if r.light and r.t - s0 > LIGHT_OFF_S: groups.setdefault(("light", s0), []).append(r)
    for (what, s0), rs in groups.items():
        chg = " (on the charger)" if any(r.st != "D" for r in rs) else ""
        if what == "light":
            add(rs[0].t, KINDS[4], f"the light at {max(r.light for r in rs)} in {len(rs)} line{'s' * (len(rs) > 1)} asleep, "
                f"{clock(rs[0].t)} → {clock(rs[-1].t)} (asleep from {clock(s0)}){chg}", [rrow(r) for r in rs[:1] + rs[-1:] if r] if len(rs) > 1 else [rrow(rs[0])])
        else:
            why = [e for e in between(L.sleep, L.sleep_t, rs[0].t - 300, rs[0].t) if e.text.startswith("sleep: woke after")][-1:] + \
                  [e for e in between(L.apps, L.apps_t, rs[0].t - 300, rs[0].t) if e.text.startswith("wake: by ")][-1:]
            add(rs[0].t, KINDS[3], f"{what} up in {len(rs)} line{'s' * (len(rs) > 1)} with ASLEEP 1, {clock(rs[0].t)} → {at(rs[-1].t)} "
                f"(asleep from {clock(s0)}: {span(rs[0].t - s0)} in){chg}", [rrow(rs[0])] + ([rrow(rs[-1])] if len(rs) > 1 else []) + [raw(e) for e in why])
    # … and a radio turned on between power 1 and power 0
    for p1, p0, seen in naps:
        if not seen: continue
        for e in between(L.apps, L.apps_t, p1 + 1, (p0 if p0 is not None else L.end) - 3):
            if e.t < since or in_any(e.t, syncs): continue
            if e.text.startswith(("wifi: radio on", "wifi: on (", "bluetooth: on", "hold: Bluetooth on", "hold: Wi-Fi on")):
                add(e.t, KINDS[3], f"a radio event {span(e.t - p1)} into the sleep of {clock(p1)}: {e.text}", [raw(e)])
    # a hold older than a day
    cand = []   # (name, from, to or None, lines)
    def old(a, b): return running(L, a, b if b is not None else L.end) > DAY
    for nm, ivs in L.holds.items():
        if nm in ("Stay on", "charger"): continue
        for a, b, why_on, why_off in ivs:
            if old(a, b):
                ev = [e for e in between(L.apps, L.apps_t, a, a) if e.text.startswith(f"hold: {nm} on")] + \
                     ([e for e in between(L.apps, L.apps_t, b, b) if e.text.startswith(f"hold: {nm} off")] if b else [])
                cand.append((nm, a, b, [raw(e) for e in ev]))
    for a, b in L.ssh_ivs:
        if old(a, b):
            cand.append(("SSH", a, b, [raw(e) for e in between(L.ssh, L.ssh_t, a, a) if e.text.startswith("SSH on ")]))
    runs = {}
    for r in L.rows + [None]:
        have = set(r.hold) if r is not None and r.hold is not None else None
        for ch in list(runs):
            if r is None or (have is not None and ch not in have):
                first, last = runs.pop(ch)
                if ch != "D" and old(first.t, last.t): cand.append((LETTERS.get(ch, ch), first.t, last.t if r is not None else None, [rrow(first), rrow(last)]))
            elif have is not None: runs[ch] = (runs[ch][0], r)
        for ch in have or ():
            if ch not in runs: runs[ch] = (r, r)
    seen_h = []
    for nm, a, b, lines in cand:
        e_ = b if b is not None else L.end
        if e_ < since or any(n == nm and a <= y and x <= e_ for n, x, y in seen_h): continue
        seen_h.append((nm, a, e_))
        t = a   # (when its 24 h of running were up)
        while t < e_ and running(L, a, t) <= DAY: t = min(e_, t + max(60, DAY - running(L, a, t)))
        add(max(t, since), KINDS[5], f"{nm}: on since {full(a)}, {'still on at the end of the logs' if b is None else 'off ' + full(b)} "
            f"({span(e_ - a)}, {span(running(L, a, e_))} of it not suspended)", lines)
    # a sleep asked that did not come
    p1_lines = [e.t for e in L.apps if e.text.startswith("power 1:")]
    for e in L.apps:
        if e.t < since or not ASKED.search(e.text) or e.t > L.end - ASK_S: continue
        if not between(p1_lines, p1_lines, e.t - 2, e.t + ASK_S):
            nxt = [x for x in between(L.apps, L.apps_t, e.t, e.t + ASK_S) if x is not e][:2]
            add(e.t, KINDS[6], f"no power 1 within {ASK_S} s of: {e.text}", [raw(e)] + [raw(x) for x in nxt])
    # Stay on set with no login for 24 h
    logins = [e for e in L.ssh if LOGIN.search(e.text) and not NO_LOGIN.search(e.text)]
    for a, b, e_on, e_off in L.stay_ivs:
        e_ = b if b is not None else L.end
        pts = [a] + [e.t for e in logins if a <= e.t <= e_] + [e_]
        gap = next(((x, y) for x, y in zip(pts, pts[1:]) if y - x > DAY), None)
        if not gap or gap[1] < since: continue
        note = "" if logins else " (ssh.txt names no login at all: it may not log them)"
        add(max(gap[0] + DAY, since), KINDS[7], f"Stay on seen on from {full(a)} to {'the end of the logs' if b is None else full(b)} ({span(e_ - a)}); "
            f"no login in ssh.txt for {span(gap[1] - gap[0])} from {full(gap[0])}{note}", [raw(e_on)] + ([raw(e_off)] if e_off else []))
    odd.sort(key=lambda o: (o[0], KINDS.index(o[1])))
    return odd


def print_sessions(L, sessions, since):
    print("1. AWAKE SESSIONS  (min by battery.tsv's lines; t/p/i/? = touched / playing untouched / idle: untouched and silent /")
    print("   not known: Amazon's screens in front, or no log of our app's then; longest idle: the longest stretch untouched and silent)")
    print(f"{'from':14}   {'to':8} {'awake':>9}  {'t/p/i/? min':>13} {'longest idle':>12} {'wifi':>4} {'bt':>7} {'mAh':>4} {'mA':>5}  in front (min)")
    shown = [S for S in sessions if S.b >= since]
    for S in shown:
        k = S.kind
        apps = ", ".join(f"{n} {mins(v)}" for n, v in S.apps.most_common(3)) or "?"
        lg = span(S.longest[1] - S.longest[0]) if S.longest else "-"
        bt = f"{mins(S.bt1)}+{mins(S.bt2)}" if S.has_bt else "?"
        ma = f"{S.ma:5.1f}" if S.ma is not None else "    ?"
        print(f"{at(S.a)} → {clock(S.b)} {span(S.len):>9}  {'/'.join(mins(k[x]) for x in ('touched', 'playing', 'idle', 'unknown')):>13} {lg:>12} "
              f"{mins(S.wifi):>4} {bt:>7} {S.mah:4d} {ma}  {apps}" + (f"  [charging {mins(S.chg)}]" if S.chg else ""))
        bits = []
        if S.woke or S.slept is not None: bits.append("woke: " + (S.woke or "?") + (f" after {span(S.slept)} asleep" if S.slept is not None else ""))
        bits.append("ended: " + S.end)
        held = [f"{LETTERS.get(c, c)} {mins(v)}" for c, v in S.holds.most_common()]
        if not held and not any(r.hold is not None for r in S.rows):
            sm = overlap(S.a, S.b, L.ssh_ivs)
            if sm >= 30: held.append(f"SSH {mins(sm)} (ssh.txt)")
            if any(x <= S.b and (y is None or y >= S.a) for x, y, _, _ in L.stay_ivs): held.append("Stay on set (ssh.txt)")
        if held: bits.append("held: " + ", ".join(held))
        hl = [e for e in between(L.apps, L.apps_t, S.a, S.b) if e.text.startswith("hold: ") and not e.text.startswith("hold: lock ")]   # (the lock's: every wake and sleep)
        print("      " + " · ".join(bits))
        for e in hl[:6]: print(f"      {clock(e.t)} {e.text}")
        if len(hl) > 6: print(f"      … {len(hl) - 6} more hold: lines")
    if not shown: print("(none)")
    print()


def print_days(L, since):
    susp = [(e.t, "disk" if "disk" in e.text else "mem") for e in L.sleep if "sleep: suspending:" in e.text]
    susp_t = [s[0] for s in susp]
    ratios = sorted(r.mah * 100 / r.cap for r in L.rows if r.cap >= 20)
    fullc = ratios[len(ratios) // 2] if ratios else 1046
    D = collections.defaultdict(lambda: collections.Counter())
    apps = collections.defaultdict(collections.Counter)
    def spread(t0, t1, mah, hib=False, secs=True):   # a suspend's hours to each day it crosses, its mAh in proportion
        t = max(t0, since)
        while t < t1:
            nxt = min(t1, next_midnight(t))
            d = D[day_of(t)]
            if secs:
                d["asleep_s"] += nxt - t
                if hib: d["hib_s"] += nxt - t
                if mah is None: d["chg_s"] += nxt - t
                else: d["asleep_dis_s"] += nxt - t
            if mah is not None: d["asleep_mah_f"] += mah * (nxt - t) / (t1 - t0)
            t = nxt
    woke = None   # the suspend that just ended (its two times), till the first step after it
    for a, b in zip(L.rows, L.rows[1:]):
        if b.t < since: continue
        g, dm = b.t - a.t, a.mah - b.mah
        chg = a.st != "D" or b.st != "D"
        if g <= AWAKE_MAX:
            # The gauge's counter stands still in a suspend and corrects itself in the first step after the wake:
            # what that step lost beyond its own current is the suspend's.
            if woke and not chg:
                own = int(round(max(0, b.ma) * g / 3600))
                spread(woke[0], woke[1], dm - own, secs=False)
                dm = own
            woke = None
            d = D[day_of(b.t)]
            _, kind, _, step = L.info[b.t]
            if b.asleep:
                d["up_s"] += g; d["asleep_s"] += g
                if b.wifi: d["wifi_asleep_s"] += g
                if b.bt: d["bt_asleep_s"] += g
                if not chg and abs(dm) <= JUMP: d["asleep_mah"] += dm; d["asleep_dis_s"] += g
            else:
                d["awake_s"] += g; d[kind + "_s"] += g
                if b.wifi: d["wifi_s"] += g
                if b.bt == 1: d["bt1_s"] += g
                elif b.bt == 2: d["bt2_s"] += g
                if b.bt is not None: d["btknown_s"] += g
                if chg: d["chg_s"] += g
                elif abs(dm) > JUMP: d["jumps"] += 1
                else:
                    d["awake_mah"] += dm; d["awake_dis_s"] += g
                    apps[day_of(b.t)][b.app] += dm
                    if b.wifi: d["wifi_mah"] += dm
        else:   # suspended (or off)
            hib = any(k == "disk" for _, k in susp[bisect.bisect_left(susp_t, a.t):bisect.bisect_left(susp_t, b.t)])
            spread(a.t, b.t, None if chg else dm, hib)
            woke = None if chg else (a.t, b.t)
    print("2. DAYS  (h; touch + play + idle + ? = awake: a minute with a touch / untouched with sound / untouched and silent /")
    print("   not known: Amazon's screens in front, or no log of ours; asleep = the sleep screen up: 'up' of it not suspended, 'hib' of it in sleeps that hibernated)")
    print(f"{'day':14} {'awake':>5} {'touch':>5} {'play':>5} {'idle':>5} {'?':>4} {'mAh':>4} {'mA':>5} | {'asleep':>6} {'up':>4} {'hib':>5} {'mAh':>4} {'mA':>5} |"
          f" {'%/day':>5} | {'wifi min':>8} {'bt idle':>7} {'bt conn':>7} | awake mAh by app")
    tot = collections.Counter()
    def line(name, x, ap):
        h = lambda k: x[k] / 3600
        amah, smah = x["awake_mah"], x["asleep_mah"] + x["asleep_mah_f"]
        sp = h("awake_s") + h("asleep_s")
        pct = (amah + smah) / fullc * 100 * 24 / sp if sp >= 1 else 0
        bt = (f"{x['bt1_s'] / 60:7.0f} {x['bt2_s'] / 60:7.0f}" if x["btknown_s"] else f"{'?':>7} {'?':>7}")
        top = ", ".join(f"{n} {v}" for n, v in ap.most_common(4) if v > 0)
        flags = (f"  [{x['jumps']} jump]" if x["jumps"] else "") + (f"  [charging {h('chg_s'):.1f} h]" if x["chg_s"] else "")
        print(f"{name:14} {h('awake_s'):5.1f} {h('touched_s'):5.1f} {h('playing_s'):5.1f} {h('idle_s'):5.1f} {h('unknown_s'):4.1f} {amah:4d} "
              f"{amah / h('awake_dis_s') if x['awake_dis_s'] else 0:5.1f} | {h('asleep_s'):6.1f} {h('up_s'):4.1f} {h('hib_s'):5.1f} {smah:4.0f} "
              f"{smah / h('asleep_dis_s') if x['asleep_dis_s'] else 0:5.2f} | {pct:5.1f} | {x['wifi_s'] / 60:8.0f} {bt} | {top}{flags}")
    alla = collections.Counter()
    for k in sorted(D):
        line(k, D[k], apps[k])
        tot.update(D[k]); alla.update(apps[k])
    if len(D) > 1: line("all", tot, alla)
    print(f"(full ≈ {fullc:.0f} mAh; mAh off the charger, gauge jumps left out, but the step after a suspend counts to it beyond its own current: the gauge corrects there; %/day = the day's drain scaled to 24 h)")
    print()
    return tot


WAKE, BACK = "a wake (on before the sleep)", " (back at a wake)"


def wifi_report(L, since):
    """Wi-Fi's on periods from apps.txt's radio events: who turned it on, how long, how it went off"""
    periods, cur = [], None
    def who_on(e):
        back = between(L.apps, L.apps_t, e.t - 20, e.t + 2)
        for x in reversed(back):
            m = re.match(r"wifi: on \((.*)\)$", x.text)
            if m: return m.group(1)
        if any(x.text.startswith("power 0: awake; Wi-Fi") and "back on" in x.text for x in between(L.apps, L.apps_t, e.t - 8, e.t + 1)): return WAKE
        if any(x.text.startswith(("status: ssh start", "ssh: on")) for x in back) or any("Turning Wi-Fi on" in x.text for x in between(L.ssh, L.ssh_t, e.t - 20, e.t + 5)): return "SSH"
        if any("SSH back on" in x.text for x in between(L.sleep, L.sleep_t, e.t - 30, e.t + 5)): return "SSH (back at the wake)"
        if any("a sync, then" in x.text or x.text.startswith("sleep: sync:") for x in between(L.sleep, L.sleep_t, e.t - 30, e.t + 90)): return "the sleep screen's sync"
        return "not ours (Amazon's side, or unlogged)"
    def why_off(e):
        back = between(L.apps, L.apps_t, e.t - 10, e.t + 1)
        for x in reversed(back):
            s = x.text
            if s.startswith("wifi: nothing needs it") or s.startswith("wifi: off (nothing needs it"): return "itself", "nothing needed it"
            if s.startswith("sleep: Wi-Fi off") or (s.startswith("power 1:") and "Wi-Fi off for the sleep" in s): return "sleep", "the sleep's cut"
            if s.startswith("wifi: off (we turned it on") or s.startswith("wifi: off in "): return "closing", "our app closing"
            m = re.match(r"wifi: off \((.*?)\)", s)
            if m: return "user", m.group(1)
            if s.startswith(("status: Wi-Fi off", "wifi: held off", "wifi: off by the user")): return "user", "the user's off"
        if any("sleep: sync:" in x.text for x in between(L.sleep, L.sleep_t, e.t - 15, e.t + 15)): return "sleep", "the sleep screen's sync, done"
        return "other", "nothing in apps.txt says why"
    def unseen_end(p, until):
        """an on period apps.txt saw no end of (our app not up): where battery.tsv's lines stop showing Wi-Fi up"""
        rs = between(L.rows, L.rows_t, p["a"], until)
        for x, y in zip(rs, rs[1:]):
            if y.t - x.t > AWAKE_MAX: return x.t
            if not x.wifi and not y.wifi and x.t - p["a"] > 90: return x.t
        return None
    def close_unseen(until):
        nonlocal cur
        t = unseen_end(cur, until) if cur else None
        if t is None: return
        cur["b"], cur["off"] = t, ("other", "no off in apps.txt (our app not up?): battery.tsv's lines stop showing it")
        periods.append(cur); cur = None
    for e in L.apps:
        if e.text.startswith("wifi: radio o"): close_unseen(e.t - 1)
        if e.text == "wifi: radio on (event)":
            if cur is None:
                cur = dict(a=e.t, by=who_on(e), b=None, off=("open", "still on at the end of the logs"))
                if cur["by"] == WAKE and periods and periods[-1]["off"][0] == "sleep" and periods[-1]["by"] != WAKE:
                    cur["by"] = periods[-1]["by"].split(BACK)[0] + BACK
        elif e.text == "wifi: radio off (event)":
            if cur is None:   # (on before our app saw it: back to where battery.tsv's lines first show it up)
                i = bisect.bisect_right(L.rows_t, e.t) - 1
                j = i
                while j >= 0 and L.rows[j].wifi and (j == i or L.rows[j + 1].t - L.rows[j].t <= AWAKE_MAX): j -= 1
                if j == i: continue
                cur = dict(a=L.rows[j + 1].t - 60, by="on already (before our app saw it)")
            cur["b"], cur["off"] = e.t, why_off(e)
            periods.append(cur); cur = None
    close_unseen(L.end)
    if cur: periods.append(cur)
    periods = [p for p in periods if (p["b"] or L.end) >= since]
    # the needs, as wifi_need.c logs them
    needs, open_ = [], {}
    held_off = collections.Counter()
    for e in L.apps:
        if STARTED.match(e.text) or EXITED.match(e.text):   # (the needs are the process's: they end with it)
            for who, a in open_.items(): needs.append((who, a, e.t, 0))
            open_.clear()
            continue
        m = re.match(r"wifi: needed by (.+?)( \(the user's\))?$", e.text)
        if m: open_.setdefault(m.group(1), e.t); continue
        m = re.match(r"wifi: (.+) is done with it \((\d+) s more\)$", e.text)
        if m and m.group(1) in open_: needs.append((m.group(1), open_.pop(m.group(1)), e.t, int(m.group(2)))); continue
        m = re.match(r"wifi: (.+) would use it, but it's held off", e.text)
        if m and e.t >= since: held_off[m.group(1)] += 1
    for who, a in open_.items(): needs.append((who, a, None, 0))
    for p in periods:
        b = p["b"] or L.end
        p["needs"] = sorted({n[0] for n in needs if n[1] <= b and (n[2] is None or n[2] + n[3] >= p["a"])})
        free = max([p["a"]] + [(n[2] + n[3]) if n[2] is not None else b for n in needs if n[1] <= b and (n[2] is None or n[2] + n[3] >= p["a"])])
        if p["by"] in ("you", "tapped"): free = max(free, p["a"] + 900)
        elif not p["needs"]: free = max(free, p["a"] + 600)   # (on by something else: the 10 min grace)
        late = [r for r in between(L.rows, L.rows_t, free + 120, b) if r.wifi and not r.asleep]
        p["late"] = len(late)
        ssh = sum(1 for r in late if (r.hold is not None and "S" in r.hold) or (r.hold is None and in_any(r.t, [(x, y if y is not None else L.end) for x, y in L.ssh_ivs])))
        snd = sum(1 for r in late if r.audio or (r.hold and "P" in r.hold))
        p["late_why"] = ", ".join(x for x in (f"SSH {ssh}" if ssh else "", f"sound {snd}" if snd else "", f"? {len(late) - max(ssh, snd)}" if len(late) > max(ssh, snd) else "") if x)
    rows = [r for r in L.rows if r.t >= since]
    aw = sum(1 for r in rows if r.wifi and not r.asleep); sl = sum(1 for r in rows if r.wifi and r.asleep)
    # each awake minute with Wi-Fi up: what wanted it then (wifi_need.c's own order of reasons)
    want = collections.Counter()
    p_t = [p["a"] for p in periods]
    ssh_ivs = [(x, y if y is not None else L.end) for x, y in L.ssh_ivs]
    for r in rows:
        if not r.wifi or r.asleep: continue
        i = bisect.bisect_right(p_t, r.t) - 1
        p = periods[i] if i >= 0 and r.t <= (periods[i]["b"] or L.end) + 90 else None
        live = sorted({n[0] for n in needs if n[1] <= r.t and (n[2] is None or r.t <= n[2] + n[3] + 60)})
        if live: want[" + ".join(live[:2]) + (" + …" if len(live) > 2 else "")] += 1
        elif p and p["by"] in ("you", "tapped") and r.t <= p["a"] + 960: want["your own on (15 min)"] += 1
        elif (r.hold is not None and "S" in r.hold) or (r.hold is None and in_any(r.t, ssh_ivs)): want["SSH on (it keeps Wi-Fi)"] += 1
        elif r.audio or (r.hold and "P" in r.hold): want["sound playing (the off waits for a pause)"] += 1
        elif p and r.t <= p["a"] + 660: want["the 10 min grace (on by something else)"] += 1
        else: want["NOTHING (no need, no SSH, no sound, past the grace)"] += 1
    print("3. WI-FI BY NEED  (ticket #13; apps.txt's \"wifi: radio on/off (event)\" and wifi_need.c's lines)")
    print(f"up in {aw} awake lines of battery.tsv (min) and {sl} with the sleep screen up; turned on {len(periods)} time{'s' * (len(periods) != 1)}")
    if want: print("awake min with Wi-Fi up, by what wanted it that minute: " + "; ".join(f"{k} {v}" for k, v in want.most_common()))
    by = collections.defaultdict(list)
    for p in periods: by[p["by"]].append(p)
    if periods:
        print(f"{'on by':56} {'times':>5} {'min':>6} {'longest':>8}   off: by itself / the sleep / the user / app closing / unexplained / still on   past its needs")
        for k, ps in sorted(by.items(), key=lambda kv: -sum((p['b'] or L.end) - p['a'] for p in kv[1])):
            ds = [(p["b"] or L.end) - p["a"] for p in ps]
            c = collections.Counter(p["off"][0] for p in ps)
            print(f"{k[:56]:56} {len(ps):5d} {sum(ds) / 60:6.0f} {max(ds) / 60:8.0f}   {c['itself']:>12} / {c['sleep']:>9} / {c['user']:>8} / {c['closing']:>11} / "
                  f"{c['other']:>11} / {c['open']:>8}   {sum(p['late'] for p in ps):>4} min")
        print("each time:")
        for p in periods:
            b = p["b"]
            print(f"  {at(p['a'])} → {clock(b) if b else '…':8} {span((b or L.end) - p['a']):>9}  on by {p['by']}; needs: {', '.join(p['needs']) or '-'}; off: {p['off'][1]}"
                  + (f"; {p['late']} min past its logged needs ({p['late_why']})" if p["late"] else ""))
    nd = collections.defaultdict(lambda: [0, 0.0, 0.0])
    for who, a, b, lg in needs:
        if (b or L.end) < since: continue
        nd[who][0] += 1; nd[who][1] += running(L, a, b or L.end); nd[who][2] += lg
    if nd: print("needs asked (times, min open while not suspended, + min of linger): " + "; ".join(f"{w} {n}, {o / 60:.0f}, +{lg / 60:.0f}" for w, (n, o, lg) in sorted(nd.items(), key=lambda kv: -kv[1][1])))
    if held_off: print("held off (the user's off) while wanted: " + ", ".join(f"{w} {n}" for w, n in held_off.most_common()))
    print()
    return periods


def bt_report(L, since, naps):
    print("4. BLUETOOTH  (ticket #55: does it cost, on with nothing connected?)")
    rows = [r for r in L.rows if r.t >= since]
    known = [r for r in rows if r.bt is not None]
    if not known:
        c = collections.Counter()
        for e in L.apps:
            if e.t >= since and e.text.startswith("power 1: staying"):
                c["on" if ("Bluetooth with it" in e.text or "Bluetooth left on" in e.text or "Bluetooth off in" in e.text) else "off" if "Bluetooth was off" in e.text else "?"] += 1
        print(f"no BT column in battery.tsv yet: minutes and cost unknown. At the sleeps of the period (apps.txt's power 1 lines): "
              f"Bluetooth on at {c['on']}, off at {c['off']}" + (f", not said at {c['?']}" if c["?"] else ""))
        print()
        return
    aw = collections.Counter(r.bt for r in known if not r.asleep); sl = collections.Counter(r.bt for r in known if r.asleep)
    print(f"awake min: off {aw[0]}, on idle {aw[1]}, connected {aw[2]}; with the sleep screen up: off {sl[0]}, on idle {sl[1]}, connected {sl[2]}"
          + (f"; {len(rows) - len(known)} lines without the column" if len(rows) > len(known) else ""))
    # comparable minutes: awake, off the charger, silent, the same Wi-Fi, light and touched or not
    strata = collections.defaultdict(lambda: {0: [], 1: []})
    for r in known:
        if r.asleep or r.st != "D" or r.audio or (r.hold and "P" in r.hold) or r.bt not in (0, 1): continue
        lt = 0 if not r.light else 1 if r.light <= 8 else 2 if r.light <= 16 else 3
        strata[(r.wifi, lt, L.info[r.t][1] == "touched")][r.bt].append(r.ma)
    w = d = n0 = n1 = 0
    out = []
    for (wifi, lt, touched), g in sorted(strata.items()):
        if len(g[0]) < 5 or len(g[1]) < 5: continue
        m0, m1 = sum(g[0]) / len(g[0]), sum(g[1]) / len(g[1])
        k = min(len(g[0]), len(g[1]))
        w += k; d += k * (m1 - m0); n0 += len(g[0]); n1 += len(g[1])
        out.append(f"  Wi-Fi {'on' if wifi else 'off'}, light {('0', '1-8', '9-16', '17-24')[lt]}, {'touched' if touched else 'untouched'}: "
                   f"on idle {m1:.1f} mA ({len(g[1])} min) against off {m0:.1f} mA ({len(g[0])} min): {m1 - m0:+.1f}")
    if w:
        print(f"comparable awake minutes (silent, off the charger, the same Wi-Fi, light and touch; 5+ min each side): idle Bluetooth costs {d / w:+.1f} mA "
              f"({n1} min on idle, {n0} min off)")
        for o in out: print(o)
    else:
        print("no comparable minutes yet (5+ silent awake minutes each with Bluetooth off and on idle at the same Wi-Fi, light and touch)")
    print()


def main(argv):
    global TZ
    days, d, host, only, save, limit = 3, None, None, False, None, LIMIT
    i = 0
    try:
        while i < len(argv):
            a = argv[i]
            if a == "--days": days = int(argv[i + 1]); i += 1
            elif a == "--ssh": host = argv[i + 1]; i += 1
            elif a == "--dir": d = argv[i + 1]; i += 1
            elif a == "--save": save = argv[i + 1]; i += 1
            elif a == "--limit": limit = int(float(argv[i + 1]) * 60); i += 1
            elif a == "--tz": TZ = zoneinfo.ZoneInfo(argv[i + 1]); i += 1
            elif a == "--oddities": only = True
            elif a.startswith("-"): raise ValueError(a)
            else: d = a
            i += 1
    except (IndexError, ValueError, zoneinfo.ZoneInfoNotFoundError):
        sys.stderr.write(__doc__); return 2
    if host:
        d = save or tempfile.mkdtemp(prefix="power-report.")
        os.makedirs(d, exist_ok=True)
        if not fetch(host, d, days): return 2
    if not d: sys.stderr.write(__doc__); return 2
    L = read_logs(d, days)
    if not L.rows and not L.apps:
        sys.stderr.write(f"power-report: no battery.tsv or apps.txt lines in {d}\n"); return 2
    since = datetime.datetime.fromtimestamp(L.end - days * DAY, TZ).replace(hour=0, minute=0, second=0, microsecond=0).timestamp()
    L.info = {}
    L.opens = [e for e in L.apps if e.text.startswith("open ")]
    L.open_t = [e.t for e in L.opens]
    L.limits = []   # the sleep setting, as awake.c's watch lines give it away: N + M, or N - M once it's past
    for e in L.apps:
        if not e.text.startswith("awake: "): continue
        m = re.match(r"awake: (\d+) min untouched.*: sleeps in (\d+) min", e.text)
        if m: L.limits.append((e.t, (int(m.group(1)) + int(m.group(2))) * 60)); continue
        m = re.match(r"awake: (\d+) min untouched.*nothing known \((\d+) min past the limit\)", e.text)
        if m and int(m.group(1)) > int(m.group(2)): L.limits.append((e.t, (int(m.group(1)) - int(m.group(2))) * 60))
    L.holds = hold_intervals(L)
    L.ssh_ivs = ssh_intervals(L)
    L.stay_obs, L.stay_ivs = stay_on(L)
    classify(L)
    naps = L.naps = find_naps(L)
    sessions = find_sessions(L, naps)
    for S in sessions: study(L, S, naps, limit)
    odd = build_oddities(L, sessions, naps, since)

    lim = sorted({S.limit // 60 for S in sessions if S.b >= since}) or [limit // 60]
    print(f"power-report: {d}: {full(since)} → {full(L.end)} (the Kindle's time, {TZ.key}); {len(L.rows)} battery lines"
          f"{' with BT LIGHT IDLE_s HOLD' if L.cols else ' (9 columns: no BT LIGHT IDLE_s HOLD)'}, {len(L.apps)} of {' + '.join(L.app_names) or 'no log of our app'}, "
          f"{len(L.ssh)} of ssh.txt; the limit: {'/'.join(str(x) for x in lim)} min untouched and silent"
          f"{'' if L.limits else ' (the default: the logs name no sleep setting)'}")
    print()
    if not only:
        print_sessions(L, sessions, since)
        print_days(L, since)
        wifi_report(L, since)
        bt_report(L, since, naps)
    print("5. ODDITIES" if not only else "ODDITIES")
    for n, (t, kind, text, lines) in enumerate(odd, 1):
        print(f"{n}. {full(t)}  {kind}: {text}")
        for x in lines: print(f"     {x}")
    if not odd: print("(none)")
    print()
    # what couldn't be told
    rows = [r for r in L.rows if r.t >= since]
    miss = []
    if not any(r.idle is not None for r in rows): miss.append("touches (no IDLE_s): 'untouched' is 'no line a hand leaves in apps.txt'; page turns in a reader leave none")
    if not any(r.hold is not None for r in rows): miss.append("what held it awake each minute (no HOLD): only SSH and Stay on, from ssh.txt; not jobs, stay_awake_while, the lock")
    if not any(r.bt is not None for r in rows): miss.append("Bluetooth's minutes and cost, Bluetooth on asleep (no BT)")
    if not any(r.light is not None for r in rows): miss.append("the light on asleep (no LIGHT)")
    w = [e for e in L.apps if e.t >= since]
    if not any(e.text.startswith("wake: by ") for e in w): miss.append("what woke it (no \"wake: by\" lines): only \"the press that woke it\"")
    if not any(e.text.startswith("hold: ") for e in w): miss.append("when holds began and ended (no \"hold:\" lines)")
    if not any(e.text.startswith("awake: ") for e in w): miss.append("the sleep setting (no \"awake: … sleeps in M min\" lines): the default limit is used")
    if not any(LOGIN.search(e.text) and not NO_LOGIN.search(e.text) for e in L.ssh): miss.append("SSH logins (ssh.txt names none)")
    if miss:
        print("NOT TOLD BY THESE LOGS")
        for m in miss: print(f"- {m}")
        print()
    c = collections.Counter(o[1] for o in odd)
    if odd: print("by kind: " + "; ".join(f"{c[k]} {k}" for k in KINDS if c[k]))
    print(f"{len(odd)} oddities")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
