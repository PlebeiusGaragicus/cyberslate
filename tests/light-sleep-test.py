#!/usr/bin/env python3
"""light-sleep-test.py — the frontlight stays off while sleeping, and deferred changes apply on wake
(cyberslate/src/boot/light.c, power_state.c).

  python3 -I tests/light-sleep-test.py [BUILD_DIR/cyberslate-host]     (default .build/cyberslate/cyberslate-host)

Runs cyberslate-host apps against MockDaemons (powerd.sock, light=5). After `power 1` the control center's sun asks
for full light (24): nothing is sent to powerd while asleep; on `power 0` powerd receives `light set 24`.
Exit 0: all as expected.
"""
import os, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mock_daemons import MockDaemons
import drive

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(prefix="lightsleep-")
home = f"{tmp}/home"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True)
open(f"{home}/config/startup.conf", "w").write("lock=none\n")
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)

ok = []
def check(name, good):
    ok.append(bool(good))
    print(f"{'ok  ' if good else 'FAIL'} {name}")

with MockDaemons(f"{tmp}/s", light=5, warmth=0) as md:
    env = dict(
        os.environ,
        **md.env(),
        CYBERSLATE_HOME=home,
        CYBERSLATE_DIR=drive.cs_dir(root),
        CYBERSLATE_SECRETS=f"{tmp}/sec",
        CYBERSLATE_RUN_DIR=f"{tmp}/run",
        CYBERSLATE_STORAGE_TEST="1",
        CYBERSLATE_LOG=log,
        CYBERSLATE_INPUT=fifo,
        CYBERSLATE_SCREEN="1072x1448@300",
        CYBERSLATE_PAUSE_SLEEP_CMD="true",
    )
    os.makedirs(f"{tmp}/run", exist_ok=True)
    p = subprocess.Popen([host, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    out, cs = open(fifo, "w"), [99990000000]

    def line(s, wait=0.6):
        cs[0] += 5
        out.write(f"{cs[0]} {s}\n")
        out.flush()
        time.sleep(wait)

    def tap(x, y):
        px, py = round(x * 1072 / 758), round(y * 1072 / 758)
        line(f"down {px} {py} 0 0", 0.08)
        line(f"up {px} {py} 0 0", 0.7)

    def logged(s):
        return os.path.exists(log) and s in open(log).read()

    def light_sets():
        return [c for c in md.powerd_cmds if c.startswith("light set ") or c.startswith("light fade ")]

    time.sleep(2)
    line("power 1 0 0 0")
    check("power 1: sleeping", logged("power 1: sleeping"))
    n0 = len(light_sets())
    tap(690, 44)   # the control center
    tap(694, 64)   # its sun: full light
    time.sleep(1)
    check("asleep: the sun's level waits for the wake", logged("light: asleep: the level 24 waits for the wake"))
    check("asleep: nothing written to powerd light", len(light_sets()) == n0)
    line("power 0 0 0 0", 1.0)
    check("power 0: light set 24 sent to powerd", "light set 24" in light_sets()[n0:] and md.light == 24)

    # Phase 2 regression: tap_reset() must NEVER drop power 1 / power 0 / powerkey 1 even with stale cs timestamp!
    n_wake_before = open(log).read().count("power 0: awake")
    out.write("1 power 1 0 0 0\n")
    out.flush()
    time.sleep(0.5)
    out.write("1 power 0 0 0 0\n")
    out.flush()
    time.sleep(0.6)
    check("stale-cs power 1 / power 0 never dropped by tap_reset()",
          open(log).read().count("power 0: awake") == n_wake_before + 1)

    out.close()
    p.terminate()
    try:
        p.wait(3)
    except subprocess.TimeoutExpired:
        p.kill()

shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
