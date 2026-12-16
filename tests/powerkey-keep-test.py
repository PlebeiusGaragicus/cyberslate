#!/usr/bin/env python3
"""
tests/powerkey-keep-test.py — the hold on the power button kept (acsbtfd's upstart job sets powerd's
preventScreenSaver to 0 when it stops, which would hand the next press to powerd and sleep the Kindle). On the Mac,
powerd's property is a file behind faked lipc-get-prop / lipc-set-prop:
  the app takes the hold; something else lets it go → taken again within PK_KEEP_MS (5 s), a line in the log;
  a sleep asked for (two taps of the button; its command lets the hold go) → not taken again while it is under way.
Usage: python3 -I tests/powerkey-keep-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
tmp = tempfile.mkdtemp(); home = f"{tmp}/home"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True); os.makedirs(f"{tmp}/bin")
pss = f"{tmp}/pss"
open(pss, "w").write("0\n")
for name, body in (("lipc-get-prop", f'case "$*" in *preventScreenSaver*) cat {pss} ;; *"powerd state"*) echo active ;; *) echo ;; esac'),
                   ("lipc-set-prop", f'case "$*" in *"preventScreenSaver "*) for a; do v=$a; done; echo "$v" > {pss} ;; esac')):
    open(f"{tmp}/bin/{name}", "w").write("#!/bin/sh\n" + body + "\n"); os.chmod(f"{tmp}/bin/{name}", 0o755)
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)
env = dict(os.environ, PATH=f"{tmp}/bin:" + os.environ["PATH"], CYBERSLATE_HOME=home, CYBERSLATE_DIR=__import__("drive").cs_dir(root),
           CYBERSLATE_SECRETS=f"{tmp}/sec", CYBERSLATE_STORAGE_TEST="1", CYBERSLATE_LOG=log, CYBERSLATE_INPUT=fifo, CYBERSLATE_SCREEN="1072x1448@300",
           CYBERSLATE_SSH_PID=f"{tmp}/no-ssh", CYBERSLATE_PAUSE_SLEEP_CMD=f"echo 0 > {pss}")   # (the sleep's command: the hold let go, no sleep)
p = subprocess.Popen([host, "apps"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs = open(fifo, "w"), [99990000000]
def line(s): cs[0] += 5; out.write(f"{cs[0]} {s}\n"); out.flush()
def held(): return open(pss).read().strip() == "1"
def wait_for(f, secs):
    t = time.time()
    while time.time() - t < secs:
        if f(): return True
        time.sleep(0.2)
    return f()
check("the app takes the hold", wait_for(held, 4))
time.sleep(1)
open(pss, "w").write("0\n")                                   # (acsbtfd's post-stop)
check("let go by something else: taken again", wait_for(held, 8))
check("… and said", "powerd's hold was gone" in open(log).read())
line("powerkey 1 0 0 0"); time.sleep(0.25); line("powerkey 1 0 0 0")   # two taps: Sleep
check("two taps ask for the sleep (the hold let go)", wait_for(lambda: not held(), 4))
time.sleep(8)
check("not taken again while the sleep is asked for", not held())
p.terminate(); p.wait()
print(open(log).read()[-1500:]) if not all(ok) else None
shutil.rmtree(tmp)
print("all as expected" if all(ok) else "NOT as expected")
