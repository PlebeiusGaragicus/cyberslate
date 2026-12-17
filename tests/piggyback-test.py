#!/usr/bin/env python3
"""
tests/piggyback-test.py — Piggyback (piggyback.c, piggyback_serve.c) on the Mac by real taps, hostnet.sh stood in for by
a script (CYBERSLATE_HOSTNET, HOSTNET_RUN), the phone's page by this test (its requests, as cyberslate/pages/piggyback.html
makes them) and ABVStudio's transcription by a server here (voice.env's TRANSCRIBE_URL). The Kindle has no internet (no
CYBERSLATE_WIFI_IF):
  Start: the Kindle's network asked for (start PID local), "1. Join"; a lease in udhcpd's file: "2. Open"; the page
  is served; a browser's hello: the card, with what it is (iPhone, Safari, iOS) and nothing handed to it yet; another
  browser's requests refused; Allow: linked, and Journal's memo that waited is handed to the page (its address, the
  key, its fields), its file fetched, its words posted back: the entry has them. A second browser while one is linked:
  busy. A request the server refuses: the entry stays without words. Stop: the network's stop asked for, the page
  gone. The network gone by itself (the guard): the screen says so.
Usage: python3 -I tests/piggyback-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, json, os, shutil, socket, struct, subprocess, sys, tempfile, threading, time, urllib.error, urllib.request
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g): ok.append(g); print(("ok   " if g else "FAIL ") + n)

# ABVStudio's stand-in: a multipart POST with the key → the words
got = {"n": 0}
class H(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        got["n"] += 1
        got["auth"], got["wav"] = self.headers.get("Authorization", ""), b"RIFF" in body and b"WAVE" in body
        want_ndjson = b'name="response_format"' in body and b"\r\n\r\nndjson" in body
        got["fmt"] = want_ndjson or (b"response_format" in body and b"text" in body)
        ws = "The tide was out and the phone carried this.".split()
        out = (json.dumps({"text": " ".join(ws), "sentences": [{"text": " ".join(ws), "start": 0.1, "end": 0.1 + 0.2 * len(ws),
               "tokens": [{"text": " " + w, "start": 0.1 + 0.2 * i, "end": 0.28 + 0.2 * i} for i, w in enumerate(ws)]}]}).encode()
               if want_ndjson else b"The tide was out and the phone carried this.\n")
        self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    def log_message(self, *a): pass
srv = http.server.HTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p

tmp = tempfile.mkdtemp(prefix="pb-")
os.makedirs(f"{tmp}/sec"); os.makedirs(f"{tmp}/run")
with open(f"{tmp}/sec/voice.env", "w") as f: f.write("API_KEY=test-key\nTRANSCRIBE_URL=http://127.0.0.1:%d/t\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n" % srv.server_port)
hn = f"{tmp}/hostnet.sh"
with open(hn, "w") as f: f.write(f'''#!/bin/sh
echo "$*" >> {tmp}/hostnet.calls
case "$1" in
start) echo "CyberSlate-TEST k7mq2xh9ra 127.0.0.1" > {tmp}/run/state; printf '\\0\\0\\0\\0\\0\\0\\0\\0' > {tmp}/run/udhcpd.leases; echo "on CyberSlate-TEST k7mq2xh9ra 127.0.0.1" ;;
stop) rm -f {tmp}/run/state; echo off ;;
esac
''')
# the home: the seed's, Journal with two voice memos whose words never came
seed = f"{tmp}/seed"
shutil.copytree(f"{root}/tools/shots-seed", seed)
os.makedirs(f"{seed}/journal/audio", exist_ok=True)
wav = b"RIFF" + struct.pack("<I", 36 + 64000) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16) + b"data" + struct.pack("<I", 64000) + bytes(64000)
# the recorder's stand-in (records a memo via the headset button before Piggyback starts)
mic = f"{tmp}/mic"
with open(mic, "w") as f: f.write('''#!/bin/sh
[ "$1" = record ] || exit 2
sleep 0.4; echo rec
while read l; do
    case "$l" in
        pause) echo paused ;;
        resume) echo resumed ;;
        stop) break ;;
    esac
done
python3 -I -c "
import os, struct, sys
n = 32000
for o in sys.argv[1:]:
    f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')   # (rossini hands it the file open: @FD)
    f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2" $4
echo "done 2.0"
''')
os.chmod(mic, 0o755)
os.makedirs(f"{seed}/pyapps", exist_ok=True)   # (what Journal says of itself at its first run: it has a sync of its own)
with open(f"{seed}/pyapps/journal.caps", "w") as f: f.write("face=0\nsync=0\nbg=1\n")
port = free_port()
s = drive.Slate("piggyback", host=host, seed=seed, env={"CYBERSLATE_HOSTNET": hn, "HOSTNET_RUN": f"{tmp}/run", "CYBERSLATE_PIGGYBACK_PORT": str(port),
                                                        "CYBERSLATE_PIGGYBACK_SPOOL": f"{tmp}/spool", "CYBERSLATE_SECRETS": f"{tmp}/sec",
                                                        "CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_MIC_CMD": mic})
jf = f"{s.home}/journal/journal.jsonl"
def memo(name): return [e for e in (json.loads(l) for l in open(jf) if l.strip()) if e.get("audio") == name][0]
# a memo by the headset's button, with no Wi-Fi: Journal comes up over this screen, records, pauses on the second
# press, and ‹ Save saves and closes it again; a headless sync requested afterward must complete and hand the memo to
# the phone rather than stopping as "closed"
import atexit
atexit.register(s.close)
s._line("headset 2"); time.sleep(2.0)
s._line("headset 2"); time.sleep(1.0)
s.tap(80, 44, 3.0)                                     # ‹ Save: saves offline voice memo and returns to Piggyback
mem = [e for e in (json.loads(l) for l in open(jf) if l.strip()) if e.get("audio")]
n1 = mem[-1]["audio"] if mem else ""
check("a memo recorded by the headset's button, saved without words (no Wi-Fi), Journal closed again",
      bool(n1) and not mem[-1].get("rec") and not mem[-1].get("heard") and s.logged("pyapp journal: ended"))
def calls():
    try: return open(f"{tmp}/hostnet.calls").read().split("\n")
    except OSError: return []
def wait(f, secs=8.0):
    t = time.time()
    while time.time() - t < secs:
        if f(): return True
        time.sleep(0.2)
    return False
def req(path, data=None, ua="Mozilla/5.0 (iPhone; CPU iPhone OS 18_7 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/27.0.1 Mobile/15E148 Safari/604.1"):
    r = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=data, headers={"User-Agent": ua})
    try:
        with urllib.request.urlopen(r, timeout=5) as a: return a.status, a.read()
    except urllib.error.HTTPError as e: return e.code, e.read()
    except OSError as e: return 0, str(e).encode()
def token():
    for l in subprocess.run(["ps", "-Ao", "args"], capture_output=True, text=True).stdout.splitlines():
        a = l.split()
        if "piggyback-serve" in a and str(port) in a: return a[a.index("piggyback-serve") + 2]
    return ""

check("it starts with nothing up", not calls() and not s.logged("piggyback: starting"))
time.sleep(2.0)                                        # (the "Saved in Journal" toast goes by itself)
s.tap(379, 585, 1.5)                                   # Start
check("Start: the Kindle's own network asked for, with no router (local)", wait(lambda: any(c.startswith("start ") and c.endswith(" local") for c in calls())))
check("the network is up, its page served", wait(lambda: s.logged("piggyback: its network is up: CyberSlate-TEST") and s.logged("piggyback: the page is up")))
tok = token()
s.shot(f"{tmp}/join.png")
check("the page's address has a token of 32 characters", len(tok) == 32)
st, body = req(f"/{tok}/")
check("the page comes", st == 200 and b"CyberSlate Piggyback" in body)
check("no token, no page", req("/")[0] == 404 and req("/" + "0" * 32 + "/")[0] == 404)
# a device joins: udhcpd's leases (8 bytes, then 36 a lease: expires, ip, mac, hostname[20], pad)
with open(f"{tmp}/run/udhcpd.leases", "wb") as f:
    f.write(bytes(8) + struct.pack(">I", 3600) + bytes([10, 42, 0, 10]) + bytes(6) + b"Test-iPhone".ljust(20, b"\0") + bytes(2))
check("a lease: a device joined, by its name", wait(lambda: s.logged("piggyback: a device joined (10.42.0.10, Test-iPhone)")))
time.sleep(1.0)
s.shot(f"{tmp}/open.png")
# the browser asks
st, body = req(f"/{tok}/hello", b"sid=")
j = json.loads(body) if st == 200 else {}
sid = j.get("sid", "")
check("hello: a session, waiting for the Kindle", st == 200 and len(sid) == 32 and j.get("state") == "wait")
check("the Kindle says who asks", wait(lambda: s.logged("piggyback: iPhone \xc2\xb7 Safari \xc2\xb7 iOS 18.7 at 127.0.0.1 asks") or s.logged("piggyback: iPhone · Safari · iOS 18.7 at 127.0.0.1 asks")))
time.sleep(1.0)
s.shot(f"{tmp}/ask.png")
check("not allowed yet: no request handed, no file", json.loads(req(f"/{tok}/next?sid={sid}")[1]).get("state") == "wait" and req(f"/{tok}/file/1?sid={sid}")[0] == 403)
check("another browser's requests are refused", req(f"/{tok}/next?sid=" + "f" * 32)[0] == 403 and req(f"/{tok}/next")[0] == 403)
check("Journal's memo has waited", not memo(n1).get("heard") and got["n"] == 0)
s.tap(516, 656, 0.6)                                   # Allow
check("Allow: logged", wait(lambda: s.logged("allowed")))

# the page from here on: it polls, and carries what it is handed
jobs, stop = [], threading.Event()
def page():
    while not stop.is_set():
        st, body = req(f"/{tok}/next?sid={sid}")
        try: j = json.loads(body)
        except ValueError: j = {}
        if j.get("job"): jobs.append(j["job"])
        time.sleep(0.4)
th = threading.Thread(target=page, daemon=True); th.start()
check("linked: the apps that sync when online do", wait(lambda: s.logged("piggyback: linked")))
check("Journal's memo is handed to the page", wait(lambda: len(jobs) >= 1, 15))
job = jobs[0] if jobs else {}
check("the request: ABVStudio's address, the key, the form's fields, the file's name",
      job.get("url") == "http://127.0.0.1:%d/t" % srv.server_port and job.get("auth") == "Bearer test-key" and
      job.get("fields") == {"response_format": "ndjson"} and job.get("name", "").endswith(".wav"))
st, data = req(f"/{tok}/{job.get('file')}?sid={sid}")
check("its file comes from the Kindle, whole", st == 200 and data[:4] == b"RIFF" and len(data) >= len(wav) - 100)
check("… and to nobody else", req(f"/{tok}/{job.get('file')}?sid=" + "f" * 32)[0] == 403)
def post_out(job, data):   # what the page does: multipart to the address, the key as its Bearer
    b = "----pb" + os.urandom(6).hex()
    body = b"".join(("--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n%s\r\n" % (b, k, v)).encode() for k, v in job["fields"].items())
    body += ("--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"%s\"\r\nContent-Type: audio/wav\r\n\r\n" % (b, job["name"])).encode() + data + ("\r\n--%s--\r\n" % b).encode()
    r = urllib.request.Request(job["url"], data=body, headers={"Authorization": job["auth"], "Content-Type": "multipart/form-data; boundary=" + b})
    with urllib.request.urlopen(r, timeout=5) as a: return a.status, a.read()
st, words = post_out(job, data)
check("ABVStudio got the recording, the key and the format", st == 200 and got.get("auth") == "Bearer test-key" and got.get("wav") and got.get("fmt"))
st, _ = req(f"/{tok}/result/{job['id']}?sid={sid}&status=200", words)
check("the answer posted back", st == 200)
check("the memo has its words", wait(lambda: memo(n1).get("heard") == 1 and memo(n1).get("text") == "The tide was out and the phone carried this."))
check("the screen counts it", wait(lambda: s.logged("carried (")))
time.sleep(1.2)
s.shot(f"{tmp}/linked.png")
# the control center while it is up: the Wi-Fi tile says Piggyback (not "Connecting…"), and a tap on it opens this
# screen rather than turning the radio off under the phone
s.tap(690, 44, 1.5)
s.shot(f"{tmp}/panel.png")
s.tap(377, 174, 1.5)                                   # the Wi-Fi tile's switch
check("the control center's Wi-Fi switch while it is up: Piggyback's screen, the network left alone",
      s.logged("open status") and not s.logged("wifi: off (the control center)") and os.path.exists(f"{tmp}/run/state")
      and not any(c.startswith("stop") for c in calls()) and s.logtext().count("open piggyback\n") == 1)
check("a second browser while one is linked: busy", json.loads(req(f"/{tok}/hello", b"sid=")[1]).get("state") == "busy")

# a request the server refuses: a second memo, asked for by hand
n2 = "V-20261112-0902.wav"
open(f"{s.home}/journal/audio/{n2}", "wb").write(wav)
with open(jf, "a") as f: f.write(json.dumps({"date": "2026-11-12", "time": "09:02", "text": "", "audio": n2, "secs": 2.0}) + "\n")
before = len(jobs)
stop.set(); th.join()                                  # the page closes: 6 s later it isn't linked
check("the page gone: not linked any more", wait(lambda: s.logged("piggyback: the phone's page stopped answering"), 12))
stop.clear(); th = threading.Thread(target=page, daemon=True); th.start()   # … and back: linked again, the apps sync again
check("the page back: the new memo is handed to it", wait(lambda: len(jobs) > before, 20))
if len(jobs) > before:
    j2 = jobs[-1]
    req(f"/{tok}/result/{j2['id']}?sid={sid}&status=503", b"busy")
    check("a refusal: the memo stays without words, and it is logged", wait(lambda: s.logged("The server answered 503 (through the phone)")) and not memo(n2).get("heard"))

s.tap(379, 796, 1.5)                                   # Stop: back to Wi-Fi
check("Stop: the network's stop asked for", wait(lambda: any(c.startswith("stop") for c in calls())))
check("… and the page is gone", wait(lambda: req(f"/{tok}/")[0] == 0))
stop.set()
s.shot(f"{tmp}/stopped.png")

# the page itself (cyberslate/pages/piggyback.html's script, under Node: tools/piggyback-page.js): started again, it asks, is
# allowed, and carries the memo that was refused
node = shutil.which("node")
s.tap(379, 585, 1.5)                                   # Start again
check("started again", wait(lambda: os.path.exists(f"{tmp}/run/state") and len([c for c in calls() if c.startswith("start ")]) == 2))
wait(lambda: token() not in ("", tok))
tok2 = token()
check("a new start, a new token", len(tok2) == 32 and tok2 != tok)
if node:
    n0 = got["n"]
    pg = subprocess.Popen([node, f"{root}/tools/piggyback-page.js", f"{root}/device/pages/piggyback.html", f"http://127.0.0.1:{port}/{tok2}", "40"],
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    check("the page asks, as whatever it is", wait(lambda: s.logged("piggyback: A device \u00b7 a browser at 127.0.0.1 asks")))
    time.sleep(1.0)
    s.tap(516, 656, 0.6)                               # Allow
    check("the page carries the memo: ABVStudio asked again, the words in Journal",
          wait(lambda: got["n"] > n0 and memo(n2).get("heard") == 1 and memo(n2).get("text") == "The tide was out and the phone carried this.", 25))
    pg.terminate()
    out = pg.communicate()[0]
    check("… and says so: waiting, linked, the answer back", "Waiting for the Kindle" in out and "state: Linked" in out and "answer back to the Kindle" in out)
else: print("(no node here: the page's own script not run)")
time.sleep(1.5)
os.unlink(f"{tmp}/run/state")                          # the network gone by itself (hostnet.sh's guard: the Kindle slept, 30 minutes)
check("the network gone by itself: the screen says so", wait(lambda: s.logged("The Kindle's network stopped")))
s.shot(f"{tmp}/gone.png")
s.close()
print("pictures:", tmp)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
