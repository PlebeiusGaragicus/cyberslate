#!/usr/bin/env python3
"""
tests/invariants-test.py — regression tests for trust-boundary invariants in root cyberslate
(docs/invariants.md): hostile Python app ops/questions, path confinement & FIFO non-blocking,
helper_poll flood fairness, Markdown recursion/quadratic guards, app_free reserved names and
uid collisions, https-once redirect/auth/URL-length guards, piggyback sid binding, and reader
ingest meta newline stripping.

Usage: python3 -I tests/invariants-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, json, os, shutil, signal, socket, ssl, subprocess, sys, tempfile, threading, time, urllib.parse, urllib.request, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"

ok = []
def check(name, cond, why=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else f"   {str(why)[:300]}"))

TMP = tempfile.mkdtemp(prefix="invariants-test-")
KD = f"{TMP}/dir"
os.makedirs(f"{KD}/vibe", exist_ok=True)
for d in ("fonts", "dict", "icons"):
    if os.path.exists(f"{ROOT}/device/{d}"):
        os.symlink(f"{ROOT}/device/{d}", f"{KD}/{d}")
os.symlink(f"{ROOT}/py", f"{KD}/py")
os.symlink(f"{ROOT}/pyapps", f"{KD}/pyapps")


def run_probe(name, script, wait_file=None, timeout=8.0, home=None, extra_env=None):
    """Run a synthetic vibe app under cyberslate-host with an open input FIFO; return (exit_code, elapsed, log)."""
    app_dir = f"{KD}/vibe/{name}"
    shutil.rmtree(app_dir, ignore_errors=True)
    os.makedirs(app_dir)
    with open(f"{app_dir}/main.py", "w") as f:
        f.write(script)
    H = home or tempfile.mkdtemp(prefix=f"home-{name}-", dir=TMP)
    os.makedirs(f"{H}/logs", exist_ok=True)
    fifo = f"{H}/in.fifo"
    if not os.path.exists(fifo):
        os.mkfifo(fifo)
    env = dict(os.environ, CYBERSLATE_DIR=KD, CYBERSLATE_HOME=H, CYBERSLATE_INPUT=fifo,
               CYBERSLATE_SCREEN="1072x1448@300", CYBERSLATE_SHOT="1", CYBERSLATE_PRIV_DIR="")
    if extra_env:
        env.update(extra_env)
    # Hold the FIFO writer open so cyberslate-host doesn't get immediate EOF on input.
    p = subprocess.Popen([host, name], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    wfd = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
    t0 = time.monotonic()
    try:
        if wait_file:
            deadline = t0 + timeout
            while time.monotonic() < deadline and p.poll() is None:
                if os.path.exists(wait_file) and os.path.getsize(wait_file) > 0:
                    break
                time.sleep(0.05)
        else:
            time.sleep(0.7)
        elapsed = time.monotonic() - t0
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait(timeout=2.0)
                return -999, time.monotonic() - t0, "hung: ignored SIGTERM"
        rc = p.returncode
    finally:
        os.close(wfd)
    out = p.stdout.read().decode("utf-8", "replace") if p.stdout else ""
    plog = f"{H}/logs/pyapp-{name}.txt"
    if os.path.exists(plog):
        out += "\n" + open(plog, errors="replace").read()
    return rc, elapsed, out


# 1. Hostile draw ops + font OOB + dashed_line dash<=0 + vglyph huge rows + malformed editor/scroll/R + nested if + rich DoS
home1 = f"{TMP}/home1"
os.makedirs(f"{home1}/logs", exist_ok=True)
os.makedirs(f"{home1}/probe1", exist_ok=True)
open(f"{home1}/probe1/.pyapp", "w").close()
fifo_pic = f"{home1}/probe1/trap.png"
os.mkfifo(fifo_pic)
real_pic = f"{home1}/probe1/ok.png"
shutil.copy(f"{ROOT}/device/icons/world.png", real_pic)
outside_pic = f"{TMP}/outside.png"
shutil.copy(f"{ROOT}/device/icons/world.png", outside_pic)
res1 = f"{home1}/probe1/done.json"

probe1_py = f"""
import json, sys

def send(obj):
    sys.stdout.write(json.dumps(obj) + "\\n")
    sys.stdout.flush()

def ask(qid, fn, args):
    send({{"q": qid, "fn": fn, "a": args}})
    while True:
        line = sys.stdin.readline()
        if not line: return None
        msg = json.loads(line)
        if msg.get("r") == qid: return msg.get("v")

sys.stdin.readline()  # hello
out = {{}}
out["bad_font_lh"] = ask(1, "line_h", [[5000000, 12], [-5, 12]])
out["bad_font_asc"] = ask(2, "ascent", [[5000000, 12], [-1, 12]])
out["bad_font_cap"] = ask(3, "cap_h", [[5000000, 12], [-1, 12]])
out["bad_font_w"] = ask(4, "text_w", [[5000000, 12, "hi"], [-1, 12, "hi"]])
out["bad_font_lines"] = ask(5, "lines", [[5000000, 12, 200, "hello world"]])
out["fifo_sz"] = ask(6, "image_size", [[{fifo_pic!r}]])
out["fifo_fit"] = ask(7, "image_fit", [[{fifo_pic!r}, 100, 100]])
out["outside_sz"] = ask(8, "image_size", [[{outside_pic!r}]])
out["outside_fit"] = ask(9, "image_fit", [[{outside_pic!r}, 100, 100]])
out["inside_sz"] = ask(10, "image_size", [[{real_pic!r}]])
out["huge_fit"] = ask(11, "image_fit", [[{real_pic!r}, 65536, 65536]])
out["app_free"] = ask(12, "app_free", [["chats"], ["memos"], ["voice"], ["cache"], ["config"], ["newspaperish"], ["myfreshapp"]])
# Hostile rich Markdown: deep nesting + 150k unmatched '['
nested = "[" * 5000 + "hi" + "](u)" * 5000
unmatched = "[ " * 150000
out["rich_nested"] = ask(13, "rich_h", [[600, 12, 100, nested, 0]])
out["rich_unmatched"] = ask(14, "rich_h", [[600, 12, 100, unmatched, 0]])

# Preload FIFO and outside image
send({{"c": "preload", "items": [[{fifo_pic!r}, 0, 0, 100, 100, 0], [{outside_pic!r}, 0, 0, 100, 100, 0]]}})

# Draw hostile frame
send({{"f": "begin"}})
send(["clear", 255])
send(["text", 5000000, 12, 40, 200, 0, "oob"])
send(["text", -5, 12, 40, 200, 0, "neg"])
send(["dashed_line", 0, 0, 100, 0, 2, 0, 0])
send(["dashed_line", 0, 0, 100000000, 0, 2, 1, 0])
send(["arc", 100, 100, 50, 2, 100000000, 0, 0])
send(["ring", 100, 100, 100000000, 2, 0])
send(["vglyph", 10, 300, 400000000, 9999])
send(["image", {fifo_pic!r}, 0, 0, 100, 100, 0, ""])
send(["image", {outside_pic!r}, 0, 0, 100, 100, 0, ""])
send(["editor", [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13]])
send(["scroll", [1, 2, 3, 4, 5, 6, 7]])
send(["R", 1, 2, ["hot_plain", 5]])
deep_if = ["clear", 255]
for _ in range(40):
    deep_if = ["if", "empty", deep_if]
send(deep_if)
send({{"f": "end", "depth": 1}})

# Confirm cyberslate-host is still alive and answers another question after drawing the hostile frame
out["alive"] = ask(15, "line_h", [[0, 12]])
with open({res1!r}, "w") as f:
    json.dump(out, f)
while sys.stdin.readline():
    pass
"""

rc1, t1, log1 = run_probe("probe1", probe1_py, wait_file=res1, timeout=10.0, home=home1)
r1 = json.load(open(res1)) if os.path.exists(res1) else {}
check("1. hostile ops/questions don't crash or hang cyberslate", bool(r1.get("alive")) and r1["alive"][0] > 0 and rc1 != -999, (rc1, t1, r1, log1[-300:]))
check("2. out-of-range font indices return 0", r1.get("bad_font_lh") == [0, 0] and r1.get("bad_font_asc") == [0, 0]
      and r1.get("bad_font_cap") == [0, 0] and r1.get("bad_font_w") == [0, 0] and r1.get("bad_font_lines") == [0], r1)
check("3. FIFO & outside-folder image paths refused without blocking",
      r1.get("fifo_sz") == [None] and r1.get("fifo_fit") == [None]
      and r1.get("outside_sz") == [None] and r1.get("outside_fit") == [None], r1)
check("4. inside-folder image allowed and huge box clamped cleanly",
      isinstance(r1.get("inside_sz"), list) and isinstance(r1["inside_sz"][0], list) and r1["inside_sz"][0][0] > 0
      and isinstance(r1.get("huge_fit"), list) and r1["huge_fit"][0] is not None and max(r1["huge_fit"][0]) <= 4096, r1)
check("5. app_free refuses reserved folders and journal uid collision (newspaperish)",
      r1.get("app_free") == [0, 0, 0, 0, 0, 0, 1], r1.get("app_free"))
check("6. hostile rich Markdown (deep nesting + 150k unmatched '[') completes fast",
      isinstance(r1.get("rich_nested"), list) and isinstance(r1.get("rich_unmatched"), list) and t1 < 5.0, (t1, r1.get("rich_nested")))

# 2. Flooding stdout doesn't lock up main loop (both during ui_loop after first frame and before first frame)
flood_py = """
import json, sys
sys.stdin.readline()
sys.stdout.write(json.dumps({"f": "begin"}) + "\\n" + json.dumps(["clear", 255]) + "\\n" + json.dumps({"f": "end", "depth": 1}) + "\\n")
sys.stdout.flush()
line = '["clear",255]\\n' * 200
while True:
    try:
        sys.stdout.write(line)
        sys.stdout.flush()
    except BrokenPipeError:
        break
"""
rc2, t2, log2 = run_probe("flood", flood_py, wait_file=None, timeout=4.0)
check("7. endless stdout flood doesn't wedge main loop (exits on SIGTERM)", rc2 != -999 and t2 < 4.5, (rc2, t2, log2[-200:]))

# 3. https-once: public redirect-to-http refused, auth over http refused, auth redirect-to-http refused, URL path > 2048 refused
def make_cert():
    k, c = f"{TMP}/k.key", f"{TMP}/c.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", k, "-out", c, "-days", "2",
                    "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost"], check=True, capture_output=True)
    return k, c

KFILE, CFILE = make_cert()

class PlainH(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Length", "5")
        self.end_headers()
        self.wfile.write(b"plain")

plain_srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), PlainH)
PLAIN_PORT = plain_srv.server_address[1]
threading.Thread(target=plain_srv.serve_forever, daemon=True).start()

class TlsH(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        if self.path == "/to-http":
            self.send_response(302)
            self.send_header("Location", f"http://localhost:{PLAIN_PORT}/plain")
            self.send_header("Content-Length", "0")
            self.end_headers()
        else:
            self.send_response(200)
            self.send_header("Content-Length", "2")
            self.end_headers()
            self.wfile.write(b"ok")

tls_srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), TlsH)
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(CFILE, KFILE)
tls_srv.socket = ctx.wrap_socket(tls_srv.socket, server_side=True)
TLS_PORT = tls_srv.server_address[1]
threading.Thread(target=tls_srv.serve_forever, daemon=True).start()

HDIR = f"{TMP}/ho"
SEC = f"{TMP}/sec"
os.makedirs(HDIR, exist_ok=True)
os.makedirs(f"{SEC}/pyapps/probe", mode=0o700, exist_ok=True)
open(f"{SEC}/pyapps/probe/svc.netrc", "w").write("machine localhost login u password p\n")

def run_ho(req_obj, mode="plain", extra_env=None):
    rp = f"{HDIR}/req.json"
    op = f"{HDIR}/out.bin"
    if os.path.exists(op): os.unlink(op)
    req_obj = dict(req_obj, out=op)
    open(rp, "w").write(json.dumps(req_obj))
    env = dict(os.environ, CYBERSLATE_CA_FILE=CFILE, CYBERSLATE_SECRETS=SEC, CYBERSLATE_PRIV_DIR="")
    if extra_env: env.update(extra_env)
    r = subprocess.run([host, "https-once", rp, "probe", "", "", mode, HDIR], env=env, capture_output=True, text=True, timeout=15)
    return r.returncode, r.stdout.strip()

rc, o = run_ho({"url": f"https://localhost:{TLS_PORT}/to-http", "public": 1}, "plain", {"CYBERSLATE_NET_LOCAL": "1"})
check("8. https-once public=1 refuses redirect to http://", rc != 0 and "https://" in o, (rc, o))

rc, o = run_ho({"url": f"http://localhost:{PLAIN_PORT}/plain", "auth": "svc"}, "auth")
check("9. https-once refuses credentials over plain http://", rc != 0 and "https://" in o, (rc, o))

rc, o = run_ho({"url": f"https://localhost:{TLS_PORT}/to-http", "auth": "svc"}, "auth")
check("10. https-once refuses redirect to http:// when carrying credentials", rc != 0 and "https://" in o, (rc, o))

rc, o = run_ho({"url": f"https://localhost:{TLS_PORT}/" + "a" * 2100}, "plain")
check("11. https-once refuses URL path longer than buffer instead of truncating", rc != 0 and "too long" in o.lower(), (rc, o))

# 4. Piggyback: allow binds to the sid shown on the card, not a newer /hello
sp = f"{TMP}/pbspool"
os.makedirs(sp, exist_ok=True)
s = socket.socket(); s.bind(("127.0.0.1", 0)); pb_port = s.getsockname()[1]; s.close()
tok = "0123456789abcdef0123456789abcdef"
pb = subprocess.Popen([host, "piggyback-serve", str(pb_port), tok, sp],
                      env=dict(os.environ, CYBERSLATE_DIR=KD, CYBERSLATE_HOME=TMP),
                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
try:
    ready_line = pb.stdout.readline().strip()
    def pb_post(path, body=""):
        req = urllib.request.Request(f"http://127.0.0.1:{pb_port}/{tok}{path}", data=body.encode(), method="POST")
        with urllib.request.urlopen(req, timeout=5) as r:
            return json.loads(r.read().decode())
    def pb_get(path):
        with urllib.request.urlopen(f"http://127.0.0.1:{pb_port}/{tok}{path}", timeout=5) as r:
            return json.loads(r.read().decode())

    h1 = pb_post("/hello")
    ask1 = pb.stdout.readline().strip()
    h2 = pb_post("/hello")
    ask2 = pb.stdout.readline().strip()
    # Send stale allow for h1's sid: h2 must NOT become allowed
    pb.stdin.write(f"allow {h1['sid']}\n"); pb.stdin.flush()
    st_stale = pb_get(f"/next?sid={h2['sid']}")
    # Now send allow for h2's sid: h2 becomes allowed
    pb.stdin.write(f"allow {h2['sid']}\n"); pb.stdin.flush()
    st_ok = pb_get(f"/next?sid={h2['sid']}")
    check("12. piggyback allow binds to specific sid (stale allow rejected, matching allow accepted)",
          ready_line.startswith("ready ") and h1["sid"] != h2["sid"] and h1["sid"] in ask1 and h2["sid"] in ask2
          and st_stale.get("state") == "wait" and st_ok.get("state") == "ok",
          (ask1, ask2, st_stale, st_ok))
finally:
    pb.terminate()
    pb.wait(timeout=3)

# 5. Reader ingest: newline in EPUB <dc:title> must not inject meta lines
ep = f"{TMP}/evil.epub"
with zipfile.ZipFile(ep, "w") as z:
    z.writestr("mimetype", "application/epub+zip")
    z.writestr("META-INF/container.xml",
               '<?xml version="1.0"?><container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
               '<rootfiles><rootfile full-path="c.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
    z.writestr("c.opf",
               '<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf" version="2.0">'
               '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
               '<dc:title>Innocent\nchapters=999999\nsource=spoof</dc:title><dc:creator>Author\nLine2</dc:creator></metadata>'
               '<manifest><item id="c1" href="c1.xhtml" media-type="application/xhtml+xml"/></manifest>'
               '<spine><itemref idref="c1"/></spine></package>')
    z.writestr("c1.xhtml", '<html><body><p>Hello reader world.</p></body></html>')

icache = f"{TMP}/icache"
os.makedirs(icache, exist_ok=True)
ir = subprocess.run([host, "reader-ingest", ep, icache], capture_output=True, text=True, timeout=15)
meta_path = ""
for dp, _, fs in os.walk(icache):
    if "meta" in fs:
        meta_path = os.path.join(dp, "meta")
        break
meta_txt = open(meta_path).read() if meta_path else ""
chap_lines = [l for l in meta_txt.splitlines() if l.startswith("chapters=")]
check("13. reader-ingest strips newlines from title/author in meta",
      ir.returncode == 0 and chap_lines == ["chapters=1"] and "source=spoof" not in meta_txt.splitlines(),
      (ir.returncode, meta_path, meta_txt))

shutil.rmtree(TMP, ignore_errors=True)
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
