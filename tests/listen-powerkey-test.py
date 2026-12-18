#!/usr/bin/env python3
"""
tests/listen-powerkey-test.py — Read Along's Listen gives the power button back when it is paused, also straight after
a power tap of its own (tests/idle-sleep-test.py's World: the Mac build, stand-in players, a stand-in powerd).
  play, power (the sleep screen), power (back to the player), pause 0.2 s later: the next power tap is the system's
  (the power menu), not the player's. The same with the pause 2.6 s later.
Usage: python3 -I tests/listen-powerkey-test.py [BUILD_DIR/cyberslate-host]
"""
import importlib.util, os, shutil, sys, tempfile, time
T = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, T)
spec = importlib.util.spec_from_file_location("idle", f"{T}/idle-sleep-test.py")
m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
from drive import make_cs_dir, ROOT
ok = []
def check(n, g, why=""):
    ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[:400]))
W = m.World
W.host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/../.build/cyberslate/cyberslate-host"
W.base = tempfile.mkdtemp(prefix="listenpk-")
W.kd = f"{W.base}/kd"
os.makedirs(f"{W.kd}/bin")
make_cs_dir(W.kd, ROOT)
for n in ("cyberslate-play", "cyberslate-noise", "cyberslate-tts"):
    open(f"{W.kd}/bin/{n}", "w").write(f"#!{sys.executable} -I\n{m.STANDIN}")
    os.chmod(f"{W.kd}/bin/{n}", 0o755)
def after_pause(gap):
    """The log's power lines for a power tap made once Listen was paused GAP s after its own power tap."""
    w = W("reader", "shortcuts", {}, {}, ())
    try:
        m.listen_playing(w); w.need("open player")
        w.power(); w.need("open listen_sleep")
        w.power(0.3); w.need("listen: power button: back to the player")
        time.sleep(gap)
        w.tap(*m.LISTEN_PLAY); w.sound("pause")
        time.sleep(1.0)
        n = len(w.logtext().splitlines())
        w.power(1.5)
        return [l[20:] for l in w.logtext().splitlines()[n:] if "power" in l or "sleeps" in l]
    finally:
        w.out.close(); w.p.terminate(); w.p.wait(5)
try:
    for gap in (0.2, 2.6):
        try: got = after_pause(gap)
        except Exception as e: got = ["%s: %s" % (type(e).__name__, e)]
        check("Listen paused %.1f s after its power tap: the next power tap opens the power menu" % gap,
              any("open power_menu" in l for l in got) and not any("the Kindle sleeps" in l for l in got), got)
finally:
    shutil.rmtree(W.base, ignore_errors=True)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
