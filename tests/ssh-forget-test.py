#!/usr/bin/env python3
"""
tests/ssh-forget-test.py — SSH › Add a computer's Forget, on the Mac: a stand-in key in a temporary
secrets folder; the small "Forget this key…" opens the warning card; Keep the key, a tap outside it and one tap on Forget
the key all leave the key; a second tap on Forget the key deletes it. Usage: python3 -I tests/ssh-forget-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, subprocess, sys, tempfile, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
tmp = tempfile.mkdtemp(); home = f"{tmp}/home"; sec = f"{tmp}/sec"
shutil.copytree(f"{root}/tools/shots-seed", home)
os.makedirs(f"{home}/logs", exist_ok=True); os.makedirs(sec)
key = f"{sec}/ssh-computer-key"
open(key, "w").write("-----BEGIN OPENSSH PRIVATE KEY-----\nstand-in\n-----END OPENSSH PRIVATE KEY-----\n")
fifo, log = f"{tmp}/in", f"{home}/logs/cyberslate.txt"
os.mkfifo(fifo)
env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=__import__("drive").cs_dir(root), CYBERSLATE_SECRETS=sec, CYBERSLATE_STORAGE_TEST="1",
           CYBERSLATE_LOG=log, CYBERSLATE_INPUT=fifo, CYBERSLATE_SCREEN="1072x1448@300", CYBERSLATE_FAKE_SSH="1")
p = subprocess.Popen([host, "ssh"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
out, cs = open(fifo, "w"), [99990000000]
def send(what, x, y):
    cs[0] += 5; out.write(f"{cs[0]} {what} {round(x*1072/758)} {round(y*1072/758)} 0 0\n"); out.flush(); time.sleep(0.08)
def tap(x, y): send("down", x, y); send("up", x, y); time.sleep(0.6)
def logged(s): return s in open(log).read()
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)
time.sleep(2)
tap(435, 44)                      # the header's Add a computer
check("Add a computer open", logged("open ssh_share"))
tap(379, 966)                     # Forget this key… (the link at the foot)
check("the link: the warning card", logged("open ssh_forget"))
tap(379, 688)                     # Keep the key
check("Keep the key: kept", os.path.exists(key) and logged("the key for computers kept"))
tap(379, 966); tap(379, 100)      # the card again; a tap outside it
check("a tap outside the card: kept", os.path.exists(key))
tap(379, 966); tap(379, 786)      # the card; Forget the key once
check("Forget the key once: armed, still kept", os.path.exists(key) and logged("(armed)"))
tap(379, 786)                     # … and again
check("Forget the key twice: forgotten", not os.path.exists(key) and logged("the key for computers forgotten"))
p.terminate(); p.wait()
print("all as expected" if all(ok) else "NOT as expected")
