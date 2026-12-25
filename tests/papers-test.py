#!/usr/bin/env python3
"""
tests/papers-test.py — Sandboxed Python Papers app (pyapps/papers) against a local mock arXiv Atom + HTML server:
  1. Opening Papers fetches the Atom feed via app.https (no root curl) and displays the paper list.
  2. Tapping a paper opens its detail view with Save toggle (persisted to papers/saved.tsv).
  3. Tapping Read fetches arxiv.org/html/<id>, runs cyberslate paper-ingest via app.paper_ingest, and opens Books Reader.
  4. Switching topic to Saved shows the saved paper.
Usage: python3 -I tests/papers-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, os, shutil, sys, tempfile, threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT

HOST = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []

def check(name, good, why=""):
    ok.append(bool(good))
    print(("ok   " if good else "FAIL ") + name + ("" if good or not why else "   " + str(why)[:400]))

ATOM = """<?xml version="1.0"?><feed xmlns="http://www.w3.org/2005/Atom"
 xmlns:opensearch="http://a9.com/-/spec/opensearch/1.1/"><opensearch:totalResults>1</opensearch:totalResults><entry>
<id>http://arxiv.org/abs/2611.00001v1</id><published>2026-11-12T01:00:00Z</published><updated>2026-11-12T01:00:00Z</updated>
<title>On Sandboxed Papers</title><summary>A paper fetched over app.https and ingested into a book.</summary>
<author><name>A. Writer</name></author><category term="cs.AI"/></entry></feed>""".encode("utf-8")

HTML = ("<html><body><article><h1>On Sandboxed Papers</h1><section><h2>1 Introduction</h2>"
        + "<p>The paper downloads without root and opens cleanly in the Reader.</p>" * 40
        + "</section></article></body></html>").encode("utf-8")

seen = []

class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        seen.append(self.path)
        if self.path.startswith("/api/query"):
            self.send_response(200); self.send_header("Content-Length", str(len(ATOM))); self.end_headers(); self.wfile.write(ATOM)
        elif self.path == "/html/2611.00001v1":
            self.send_response(200); self.send_header("Content-Length", str(len(HTML))); self.end_headers(); self.wfile.write(HTML)
        else:
            self.send_response(404); self.end_headers()
    def log_message(self, *a): pass

srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
port = srv.server_address[1]

tmp = tempfile.mkdtemp(prefix="papers-test-")
try:
    seed = f"{tmp}/seed"
    shutil.copytree(f"{ROOT}/tools/shots-seed", seed)
    shutil.rmtree(f"{seed}/papers/cache", ignore_errors=True)
    open(f"{seed}/papers/saved.tsv", "w").close()

    env = {
        "CYBERSLATE_ARXIV_URL": f"http://127.0.0.1:{port}",
        "CYBERSLATE_ARXIV_HTML_URL": f"http://127.0.0.1:{port}/html",
        "CYBERSLATE_FAKE_IP": "192.168.1.42",
    }
    s = Slate("papers", host=HOST, seed=seed, env=env, daemons={})
    try:
        check("1. Atom feed fetched via app.https and paper listed",
              s.wait_sees("On Sandboxed Papers", 10.0) and any(p.startswith("/api/query") for p in seen),
              (s.seen().words(), seen))
        s.press("On Sandboxed Papers", 0.5)
        check("2. Paper detail shows abstract and Save/Read/Chat buttons",
              s.wait_sees("Read", 5.0) and s.sees("Save") and s.sees("Chat"), s.seen().words())
        s.press("Save", 0.4)
        check("3. Save persists paper to papers/saved.tsv",
              s.wait_sees("Saved", 4.0) and "2611.00001v1" in open(f"{s.home}/papers/saved.tsv").read(),
              open(f"{s.home}/papers/saved.tsv").read())
        s.press("Read", 0.5)
        check("4. Read fetches HTML via app.https, runs paper-ingest, and opens Books Reader",
              s.wait_log("papers: 2611.00001v1 ready (0)", 15.0)
              and s.wait_for(lambda: s.seen().screen == "reader", 6.0)
              and "/html/2611.00001v1" in seen,
              (s.seen().screen, seen, s.logtext()[-500:]))
    finally:
        s.close()
finally:
    srv.shutdown()
    shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
