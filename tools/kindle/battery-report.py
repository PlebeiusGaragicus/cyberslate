#!/usr/bin/env python3
"""battery-report.py — the Kindle Basic 2024's battery over time, from its own logs.

    python3 -I tools/kindle/battery-report.py DIR [--days N] [--sleeps]
    python3 -I tools/kindle/battery-report.py --ssh HOST [--days N] [--sleeps]   (fetches with tools/kssh into a temp dir)

DIR holds the device's /mnt/us/cyberslate/logs files: battery.tsv (+ .1; battlog.c, a line a minute while awake,
EPOCH CAP% CHARGE_mAh mA STATUS APP WIFI AUDIO ASLEEP) and sleep.txt (sleepscreen.c: "sleep: suspending: mem|disk",
"woke after N s"). Over USB: DIR = /Volumes/Kindle/cyberslate/logs.

Per day (Pacific): hours awake and asleep, the mAh each cost, asleep mA, awake mAh by app and with Wi-Fi on, and
the day's drain as % of the battery. --sleeps lists every sleep (a gap of 20+ min between lines, off the charger):
its length, RAM / hibernation / both, mAh and mean mA. The gauge (bd71827) counts in 1 mAh steps, updates only
when awake, and now and then corrects itself by tens of mAh in a minute: those minutes are flagged ("jump") and
left out of the awake totals; trust averages over days more than any single sleep.
"""
import collections, datetime, os, subprocess, sys, tempfile, zoneinfo

TZ = zoneinfo.ZoneInfo("America/Los_Angeles")
GAP = 20 * 60          # a gap this long between lines = asleep
AWAKE_MAX = 5 * 60     # a gap this short = awake (battlog writes every 60 s)
JUMP = 8               # mAh in one awake step: a gauge correction, not a drain


def fetch(host, out):
    kssh = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "kssh")
    for name in ("battery.tsv.1", "battery.tsv", "sleep.txt.1", "sleep.txt"):
        with open(os.path.join(out, name), "wb") as f:
            subprocess.run([kssh, host, "-o", "ConnectTimeout=10", f"cat /mnt/us/cyberslate/logs/{name} 2>/dev/null"],
                           stdout=f, check=False)


def load_rows(d):
    rows = []
    for name in ("battery.tsv.1", "battery.tsv"):
        p = os.path.join(d, name)
        if not os.path.exists(p): continue
        for line in open(p, errors="replace"):
            f = line.split()
            if len(f) < 9 or line.startswith("#"): continue
            try:
                rows.append(dict(t=int(f[0]), cap=int(f[1]), mah=int(f[2]), ma=int(f[3]), st=f[4], app=f[5],
                                 wifi=f[6] == "1", audio=f[7] == "1", asleep=f[8] == "1"))
            except ValueError:
                pass
    rows.sort(key=lambda r: r["t"])
    return rows


def load_suspends(d):
    """[(epoch, 'mem'|'disk')] from sleep.txt's "sleep: suspending:" lines."""
    out = []
    for name in ("sleep.txt.1", "sleep.txt"):
        p = os.path.join(d, name)
        if not os.path.exists(p): continue
        for line in open(p, errors="replace"):
            if "sleep: suspending:" not in line: continue
            try:
                t = datetime.datetime.strptime(line[:19], "%Y-%m-%d %H:%M:%S").replace(tzinfo=TZ).timestamp()
            except ValueError:
                continue
            out.append((t, "disk" if "disk" in line else "mem"))
    return out


def day_of(t):
    return datetime.datetime.fromtimestamp(t, TZ).strftime("%Y-%m-%d %a")


def hm(t):
    return datetime.datetime.fromtimestamp(t, TZ).strftime("%m-%d %H:%M")


def main(argv):
    days, show_sleeps, d, host = 7, False, None, None
    i = 0
    while i < len(argv):
        a = argv[i]
        if a == "--days": days = int(argv[i + 1]); i += 1
        elif a == "--sleeps": show_sleeps = True
        elif a == "--ssh": host = argv[i + 1]; i += 1
        elif a.startswith("-"): sys.exit(__doc__)
        else: d = a
        i += 1
    if host:
        d = tempfile.mkdtemp(prefix="battery-report.")
        fetch(host, d)
    if not d: sys.exit(__doc__)
    rows = load_rows(d)
    if len(rows) < 2: sys.exit(f"battery-report: no battery.tsv lines in {d}")
    susp = load_suspends(d)
    ratios = sorted(r["mah"] * 100 / r["cap"] for r in rows if r["cap"] >= 20)
    full = ratios[len(ratios) // 2] if ratios else 1034
    since = rows[-1]["t"] - days * 86400

    D = collections.defaultdict(lambda: dict(awake_s=0, awake_mah=0, asleep_s=0, asleep_mah=0, hib_s=0, chg_s=0,
                                             wifi_mah=0, jumps=0, apps=collections.Counter(), unknown_s=0))
    sleeps = []
    for a, b in zip(rows, rows[1:]):
        if b["t"] < since: continue
        g, dm = b["t"] - a["t"], a["mah"] - b["mah"]
        day = D[day_of(a["t"])]
        if a["st"] != "D" or b["st"] != "D":
            day["chg_s"] += g
            continue
        if g <= AWAKE_MAX:
            if dm > JUMP or dm < -JUMP:
                day["jumps"] += 1
                continue
            day["awake_s"] += g; day["awake_mah"] += dm
            day["apps"][a["app"]] += dm
            if a["wifi"]: day["wifi_mah"] += dm
        elif g >= GAP:
            kinds = {k for t, k in susp if a["t"] <= t < b["t"]}
            kind = "hib" if kinds == {"disk"} else "ram+hib" if "disk" in kinds else "ram" if kinds else "?"
            day["asleep_s"] += g; day["asleep_mah"] += dm
            if "disk" in kinds: day["hib_s"] += g
            sleeps.append((a, b, kind))
        else:
            day["unknown_s"] += g; day["asleep_mah"] += dm; day["asleep_s"] += g

    print(f"battery-report: {len(rows)} lines, {hm(rows[0]['t'])} to {hm(rows[-1]['t'])} Pacific; "
          f"full ≈ {full:.0f} mAh (charge / %); last {days} days")
    print()
    print(f"{'day':15} {'awake':>6} {'mAh':>5} {'mA':>5}  {'asleep':>6} {'hib':>5} {'mAh':>5} {'mA':>5}  "
          f"{'%/day':>5}  {'wifi':>4}  awake mAh by app")
    tot = collections.Counter()
    for k in sorted(D):
        x = D[k]
        aw, sl = x["awake_s"] / 3600, x["asleep_s"] / 3600
        span = aw + sl
        pct = (x["awake_mah"] + x["asleep_mah"]) / full * 100 * (24 / span) if span >= 1 else 0
        apps = ", ".join(f"{n} {v}" for n, v in x["apps"].most_common(4) if v > 0)
        flags = (f"  [{x['jumps']} jump]" if x["jumps"] else "") + (f"  [charging {x['chg_s'] / 3600:.1f} h]" if x["chg_s"] else "")
        print(f"{k:15} {aw:5.1f}h {x['awake_mah']:5d} {x['awake_mah'] / aw if aw else 0:5.1f}  "
              f"{sl:5.1f}h {x['hib_s'] / 3600:4.1f}h {x['asleep_mah']:5d} {x['asleep_mah'] / sl if sl else 0:5.2f}  "
              f"{pct:5.1f}  {x['wifi_mah']:4d}  {apps}{flags}")
        for f in ("awake_s", "awake_mah", "asleep_s", "asleep_mah", "hib_s"): tot[f] += x[f]
    aw, sl = tot["awake_s"] / 3600, tot["asleep_s"] / 3600
    if aw + sl:
        print(f"{'all':15} {aw:5.1f}h {tot['awake_mah']:5d} {tot['awake_mah'] / aw if aw else 0:5.1f}  "
              f"{sl:5.1f}h {tot['hib_s'] / 3600:4.1f}h {tot['asleep_mah']:5d} {tot['asleep_mah'] / sl if sl else 0:5.2f}  "
              f"{(tot['awake_mah'] + tot['asleep_mah']) / full * 100 * 24 / (aw + sl):5.1f}")
    print("\n(awake = battlog minutes, gauge jumps left out; asleep = gaps of 20+ min; hib = sleeps with a "
          "'suspending: disk' in sleep.txt, logged since 2026-11-10; %/day = the day's drain scaled to 24 h)")

    if show_sleeps:
        print(f"\n{'sleep':24} {'hours':>5} {'kind':>7} {'mAh':>4} {'mA':>5}  cap")
        for a, b, kind in sleeps:
            g, dm = (b["t"] - a["t"]) / 3600, a["mah"] - b["mah"]
            print(f"{hm(a['t'])} → {hm(b['t'])[6:]:5}   {g:5.1f} {kind:>7} {dm:4d} {dm / g:5.2f}  {a['cap']}→{b['cap']}%")


if __name__ == "__main__":
    main(sys.argv[1:])
