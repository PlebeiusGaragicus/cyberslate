#!/usr/bin/env python3
"""
tests/jail-test.py — Python app confinement (toolkit/jail.c, pyapp.c): an app cannot read other apps' data or escape
its own directory.

On the Mac (no namespaces there; in tools/check.sh): the paths an app names are opened beneath its data folder, no
symlink followed, by the programs that run for it; and an app's data folder is only ever one the system marked.
  1. `rossini https-once … ROOT`: a body file and an answer's file in the folder work
  2. … a body file that is a link out of the folder, in a linked folder, past "..", or outside: not read, not sent
  3. … an answer's file that is a link out, or in a linked folder: the file outside untouched
  4. … a request file that is a link out: not read
  5. `rossini llm-once REQ STREAM ROOT`: a stream file that is a link out: the file outside untouched
  6. an app whose data folder's name is taken by something else (no .pyapp in it) doesn't start, and says so
  7. … with no folder there: it starts, the folder made and marked

On the Kindle (`--kindle cyberslate.local`, over SSH; the real thing: rossini is root there and /mnt/us checks no owner):
a probe app, tests/jail-test.py's own, installed for the test and removed after.
  8. cold (`rossini pyapp-jail`): its uid is its own, not root's or nobody's; of /mnt/us it sees its folder, its data,
     the SDK; not the Journal, another app's data, the binaries, /var/local, /proc, /etc; it writes its data and its
     __pycache__ and nothing else; it can't become root
  9. warm (opened as a tile is: a fork of the warm Python): the same, from inside the running app
 10. a grant `reads=journal` (root's file): Journal's folder readable, not writable; without it, not there
 11. `rossini https-once` as the app's: a body file outside its data folder isn't sent
Usage: python3 -I tests/jail-test.py [BUILD_DIR/cyberslate-host] | --kindle HOST
"""
import http.server, json, os, shutil, subprocess, sys, tempfile, threading, time
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-500:]))

PROBE = r'''
import json, os
def rd(p):
    try:
        with open(p, "rb") as f: f.read(16)
        return True
    except OSError as e: return e.strerror
def ls(p):
    try: return sorted(os.listdir(p))
    except OSError as e: return e.strerror
def wr(p):
    try:
        with open(p, "ab"): pass
        os.unlink(p)
        return True
    except OSError as e: return e.strerror
def probe(app="jailprobe"):
    H = "/mnt/us/cyberslate"
    r = {"uid": os.getuid(), "gid": os.getgid(), "groups": os.getgroups(), "/": ls("/"), "us": ls("/mnt/us"), "home": ls(H),
         "base": ls("/mnt/base-us"), "proc": ls("/proc"), "etc": ls("/etc"), "var": ls("/var"),
         "journal": rd(H + "/journal/journal.jsonl"), "journal_w": wr(H + "/journal/zz-probe"), "todo": ls(H + "/calendar"),
         "old_journal": ls("/mnt/us/journal"), "documents": ls("/mnt/us/documents"), "secret": rd("/var/local/cyberslate/llm.env"),
         "bin": rd(H + "/bin/cyberslate"), "sdk_w": wr(H + "/py/zz-probe"), "code_w": wr("%s/pyapps/%s/zz-probe" % (H, app)),
         "pyc_w": wr("%s/pyapps/%s/__pycache__/zz-probe" % (H, app)), "data_w": wr("%s/%s/zz-probe" % (H, app)),
         "tmp_w": wr("/tmp/zz-probe")}
    try: os.setuid(0); r["root"] = True
    except OSError as e: r["root"] = e.strerror
    try: os.kill(1, 0); r["kill1"] = True
    except OSError as e: r["kill1"] = e.strerror
    return r
if __name__ == "__main__": print(json.dumps(probe()))
'''
MAIN = r'''
import json, os, slate
from slate import *
import probe
class P(Screen):
    name = "p"
    def enter(self):
        with open(os.path.join(self.app.data, "probe.json"), "w") as f: json.dump(probe.probe(), f)
    def draw(self, d):
        d.clear(WHITE)
        d.header("Jail probe")
    def event(self, e):
        if e.type == "tap" and e.hot == HOT_BACK: self.app.pop()
app = slate.App("jailprobe", P)
'''


def confined(r, what, reads_journal=False):
    """The checks on a probe's answer R."""
    nobody = 99
    check(f"{what}: its own uid (not root's, not nobody's), no group", r["uid"] >= 100000 and r["gid"] == r["uid"] and r["groups"] == [], r)
    check(f"{what}: / holds only what it was given", set(r["/"]) <= {".old", "dev", "lib", "mnt", "tmp"} and r["us"] == ["cyberslate"], (r["/"], r["us"]))
    want = {"jailprobe", "py", "pyapps"} | ({"journal"} if reads_journal else set())
    check(f"{what}: of /mnt/us/cyberslate: its data, the SDK, its folder" + (", Journal's data" if reads_journal else ""), set(r["home"]) == want, r["home"])
    check(f"{what}: /mnt/base-us holds only the Python", r["base"] == ["python3"], r["base"])
    check(f"{what}: no /proc, /etc, /var", all(isinstance(r[k], str) for k in ("proc", "etc", "var")), (r["proc"], r["etc"], r["var"]))
    if reads_journal: check(f"{what}: the Journal readable, not writable", r["journal"] is True and r["journal_w"] != True, (r["journal"], r["journal_w"]))
    else: check(f"{what}: no Journal", r["journal"] != True and isinstance(r["old_journal"], str), (r["journal"], r["old_journal"]))
    check(f"{what}: no other app's data, no Kindle documents, no secrets, no binaries",
          all(r[k] is not True and not isinstance(r[k], list) for k in ("todo", "documents", "secret", "bin")), r)
    check(f"{what}: writes its data, its __pycache__ and /tmp; not the SDK, not its own code",
          r["data_w"] is True and r["pyc_w"] is True and r["tmp_w"] is True and r["sdk_w"] is not True and r["code_w"] is not True, r)
    check(f"{what}: can't become root or signal init", r["root"] is not True and r["kill1"] is not True, (r["root"], r["kill1"]))
    _ = nobody


def kindle(hostname):
    def K(cmd, inp=None, t=60):
        r = subprocess.run([f"{ROOT}/tools/kssh", hostname, cmd], input=inp, capture_output=True, timeout=t)
        return r.returncode, r.stdout.decode(errors="replace"), r.stderr.decode(errors="replace")
    H, PY = "/mnt/us/cyberslate", "/mnt/base-us/python3/bin/python3.14"
    R = os.environ.get("JAIL_TEST_ROSSINI") or f"{H}/bin/cyberslate"   # (a build not deployed yet: copied to the Kindle's /tmp)
    rc, o, e = K("id -u; cat /mnt/us/cyberslate/VERSION")
    if rc: sys.exit("can't reach %s over SSH: %s" % (hostname, e[-200:]))
    print("the Kindle:", o.split("\n")[1])
    K(f"mkdir -p {H}/pyapps/jailprobe")
    K(f"cat > {H}/pyapps/jailprobe/probe.py", PROBE.encode())
    K(f"cat > {H}/pyapps/jailprobe/main.py", MAIN.encode())
    K(f"printf '{{\"name\": \"Jail probe\", \"after\": \"kindle\"}}\\n' > {H}/pyapps/jailprobe/app.json")   # (Apps' second tile)
    try:
        # 8. cold
        rc, o, e = K(f"{R} pyapp-jail jailprobe {PY} -I -S {H}/pyapps/jailprobe/probe.py")
        try: r = json.loads(o)
        except ValueError: r = None
        check("8 cold: the probe ran in the app's namespace", rc == 0 and r, (rc, o[-300:], e[-300:]))
        if r: confined(r, "8 cold")
        # 10. the grant
        K(f"mkdir -p /var/local/cyberslate/grants && echo 'reads=journal' > /var/local/cyberslate/grants/jailprobe && chmod 600 /var/local/cyberslate/grants/jailprobe")
        rc, o, e = K(f"{R} pyapp-jail jailprobe {PY} -I -S {H}/pyapps/jailprobe/probe.py")
        try: r = json.loads(o)
        except ValueError: r = None
        check("10 with reads=journal: the probe ran", rc == 0 and r, (rc, o[-300:], e[-300:]))
        if r: confined(r, "10 reads=journal", reads_journal=True)
        K("rm -f /var/local/cyberslate/grants/jailprobe")
        # 9. warm: opened as a tile is. Apps started anew (it finds the probe's folder; `launch.sh APP` would start a
        # rossini whose warm Python isn't ready yet: a cold start), its warm Python waited for, then a tap on the tile
        APPS = f"sh {H}/launch.sh about > /dev/null 2>&1; sleep 1; sh {H}/launch.sh apps checked > /dev/null 2>&1"   # (`apps` over Apps would only close it)
        K(f"rm -f {H}/jailprobe/probe.json; {APPS}", t=90)
        time.sleep(4)
        x, y = round(292 * 1072 / 758), round(148 * 1072 / 758)
        K("f=$(ls /tmp/cyberslate/input.* 2>/dev/null | grep -v moves | head -n 1); cs=$(cut -d' ' -f1 /proc/uptime | tr -d .); "
          f"echo \"$cs down {x} {y} 0 0\" > $f; usleep 80000; echo \"$((cs + 8)) up {x} {y} 0 0\" > $f")
        r = None
        for _ in range(40):
            rc, o, e = K(f"cat {H}/jailprobe/probe.json 2>/dev/null")
            if rc == 0 and o.strip():
                try: r = json.loads(o); break
                except ValueError: pass
            time.sleep(0.5)
        rc, log, e = K(f"tail -n 12 {H}/logs/pyapp-jailprobe.txt")
        check("9 warm: the app opened and probed from inside", r, log[-400:])
        check("9 warm: … as a fork of the warm Python", "from the warm Python" in log, log[-400:])
        if r: confined(r, "9 warm")
        # 11. a web request of the app's, its body a file outside its data folder
        req = {"method": "POST", "url": "http://127.0.0.1:9/x", "body_file": f"{H}/journal/journal.jsonl", "out": f"{H}/jailprobe/out.txt", "timeout": 3000}
        K(f"mkdir -p {H}/jailprobe/.jobs && cat > {H}/jailprobe/.jobs/9.json", json.dumps(req).encode())
        rc, o, e = K(f"{R} https-once {H}/jailprobe/.jobs/9.json jailprobe '' '' plain {H}/jailprobe")
        check("11 https-once: a body file outside the app's data folder isn't read", "No body file" in o, (rc, o, e))
        K(f"ln -s {H}/journal/journal.jsonl {H}/jailprobe/link")
        req["body_file"] = f"{H}/jailprobe/link"
        K(f"cat > {H}/jailprobe/.jobs/9.json", json.dumps(req).encode())
        rc, o, e = K(f"{R} https-once {H}/jailprobe/.jobs/9.json jailprobe '' '' plain {H}/jailprobe")
        check("11 … nor one that is a link to it", "No body file" in o, (rc, o, e))
    finally:
        K(f"sh {H}/launch.sh about > /dev/null 2>&1; sleep 1; sh {H}/launch.sh apps checked > /dev/null 2>&1", t=90)   # (Apps anew: the probe's process ended)
        K(f"rm -rf {H}/pyapps/jailprobe {H}/pyapps/jailprobe.good {H}/pyapps/jailprobe.caps {H}/pyapps/jailprobe.bad {H}/pyapps/jailprobe.face "
          f"{H}/jailprobe {H}/logs/pyapp-jailprobe.txt /var/local/cyberslate/grants/jailprobe")


def mac(host):
    TMP = tempfile.mkdtemp(prefix="jail-test-")
    KD = __import__("drive").cs_dir(ROOT)
    home, sec = f"{TMP}/home", f"{TMP}/sec"
    data = f"{home}/probe"
    os.makedirs(f"{data}/.jobs"); os.makedirs(f"{home}/logs"); os.makedirs(sec, mode=0o700)
    outside = f"{TMP}/outside.txt"
    def secret():
        with open(outside, "w") as f: f.write("SECRET-OUTSIDE")
    secret()
    os.makedirs(f"{TMP}/elsewhere")
    with open(f"{TMP}/elsewhere/inner.txt", "w") as f: f.write("SECRET-ELSEWHERE")
    got = []
    class Hd(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_POST(self):
            got.append(self.rfile.read(int(self.headers.get("Content-Length", 0))))
            b = b'{"ok":1}' if self.path != "/v1/chat/completions" else b"no"
            self.send_response(200 if self.path != "/v1/chat/completions" else 500)
            self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    srv = http.server.HTTPServer(("127.0.0.1", 0), Hd)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    URL = "http://127.0.0.1:%d" % srv.server_port
    env = dict(os.environ, CYBERSLATE_HOME=home, CYBERSLATE_DIR=KD, CYBERSLATE_SECRETS=sec)

    def once(body_file=None, out=None, reqpath=None):
        got.clear()
        req = {"method": "POST", "url": URL + "/x", "out": out or f"{data}/out.txt", "timeout": 5000}
        if body_file: req["body_file"] = body_file
        p = f"{data}/.jobs/1.json"
        with open(p, "w") as f: json.dump(req, f)
        r = subprocess.run([host, "https-once", reqpath or p, "probe", "", "", "plain", data], env=env, capture_output=True, text=True, timeout=30)
        return r.returncode, r.stdout

    with open(f"{data}/body.txt", "w") as f: f.write("mine")
    rc, o = once(f"{data}/body.txt")
    check("1 a body file and an answer's file in the folder", rc == 0 and got == [b"mine"] and open(f"{data}/out.txt").read() == '{"ok":1}', (rc, o, got))
    os.symlink(outside, f"{data}/link")
    os.symlink(f"{TMP}/elsewhere", f"{data}/dir")
    for name, bf in (("a link out of the folder", f"{data}/link"), ("in a linked folder", f"{data}/dir/inner.txt"),
                     ('past ".."', f"{data}/../../outside.txt"), ("outside", outside)):
        rc, o = once(bf)
        check(f"2 a body file {name}: not read, nothing sent", rc == 1 and "No body file" in o and not got, (rc, o, got))
    os.symlink(outside, f"{data}/outlink")
    rc, o = once(f"{data}/body.txt", out=f"{data}/outlink")
    check("3 an answer's file that is a link out: the file outside untouched", open(outside).read() == "SECRET-OUTSIDE", (rc, o))
    rc, o = once(f"{data}/body.txt", out=f"{data}/dir/new.txt")
    check("3 … in a linked folder: not written there", rc == 1 and sorted(os.listdir(f"{TMP}/elsewhere")) == ["inner.txt"], (rc, o, os.listdir(f"{TMP}/elsewhere")))
    with open(f"{TMP}/req.json", "w") as f: json.dump({"method": "POST", "url": URL + "/x", "out": f"{data}/o2.txt"}, f)
    os.symlink(f"{TMP}/req.json", f"{data}/.jobs/2.json")
    rc, o = once(reqpath=f"{data}/.jobs/2.json")
    check("4 a request file that is a link out: not read", rc == 1 and "No request" in o and not got, (rc, o, got))
    # 5. llm-once's stream
    with open(f"{sec}/llm.env", "w") as f: f.write("LLM_URL=%s/v1\nAPI_KEY=k\nMODEL=m\n" % URL)
    with open(f"{data}/.jobs/3.json", "w") as f: json.dump({"system": "s", "user": "u"}, f)
    os.symlink(outside, f"{data}/stream")
    r = subprocess.run([host, "llm-once", f"{data}/.jobs/3.json", f"{data}/stream", data], env=env, capture_output=True, text=True, timeout=60)
    check("5 llm-once: a stream file that is a link out: the file outside untouched", open(outside).read() == "SECRET-OUTSIDE", (r.returncode, r.stdout[-200:]))
    os.symlink(f"{TMP}/req.json", f"{data}/.jobs/4.json")
    r = subprocess.run([host, "llm-once", f"{data}/.jobs/4.json", "", data], env=env, capture_output=True, text=True, timeout=60)
    check("5 … a request that is a link out: not read", r.returncode == 1 and "No request" in r.stdout, (r.returncode, r.stdout[-200:]))
    # 6, 7. the data folder's mark
    def shot(h):
        e = dict(os.environ, CYBERSLATE_HOME=h, CYBERSLATE_DIR=KD, CYBERSLATE_SECRETS=sec, CYBERSLATE_SCREEN="1072x1448@300", CYBERSLATE_PREVIEW="1", SHOT_NOW="1794508200",
                 TZ="PST8PDT,M3.2.0,M11.1.0")
        subprocess.run([host, "shot", "eyeball", f"{h}/shot.png"], env=e, capture_output=True, timeout=60)
        try: return open(f"{h}/logs/pyapp-eyeball.txt", errors="replace").read()
        except OSError: return ""
    h2 = f"{TMP}/home2"
    os.makedirs(f"{h2}/eyeball"); os.makedirs(f"{h2}/logs")
    with open(f"{h2}/eyeball/someone-elses", "w") as f: f.write("x")
    log = shot(h2)
    check("6 a data folder's name taken by something else: the app doesn't start, and says so",
          "its data folder's name is taken" in log and "first frame" not in log, log[-300:])
    h3 = f"{TMP}/home3"
    os.makedirs(f"{h3}/logs")
    log = shot(h3)
    check("7 no folder there: it starts, the folder made and marked", "first frame" in log and os.path.isfile(f"{h3}/eyeball/.pyapp"), log[-300:])
    shutil.rmtree(TMP, ignore_errors=True)


if len(sys.argv) > 2 and sys.argv[1] == "--kindle": kindle(sys.argv[2])
else: mac(sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host")
print("%d of %d passed" % (sum(ok), len(ok)))
sys.exit(0 if all(ok) else 1)
