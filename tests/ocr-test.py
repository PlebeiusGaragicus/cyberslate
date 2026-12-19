#!/usr/bin/env python3
"""
tests/ocr-test.py — Experiments › OCR (pyapps/ocr: LocalSend upload, ABVStudio sync, e-ink Markdown & page
viewer, Blank Slate handoff, safe two-step delete) on the Mac against a local mock ABVStudio /ocr server:
  1. opening fetches GET /ocr/docs with the granted Bearer key (never logged) and draws the list;
  2. tapping a document fetches GET /ocr/docs/{id}/markdown, caches it locally, and renders Markdown;
  3. tapping Pages fetches GET /ocr/docs/{id}/pages/1.jpg and displays the e-ink page image;
  4. tapping trash opens Confirm (does NOT delete on first tap); confirming sends DELETE /ocr/docs/{id};
  5. reopening with the server down still displays cached docs and opens cached Markdown offline.
Usage: python3 -I tests/ocr-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server
import json
import os
import shutil
import struct
import sys
import tempfile
import threading
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, png_rows

host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []


def check(name, cond, why=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else "   " + str(why)[-500:]))


def tiny_png():
    """Minimal valid 4x4 grayscale PNG bytes for page image mock."""
    raw = b"".join(b"\x00" + b"\xc8\xc8\xc8\xc8" for _ in range(4))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 4, 4, 8, 0, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


KEY = "k-ocr-987"
STATE = {
    "up": True,
    "docs": [
        {
            "id": "doc-alpha",
            "title": "Field Manual Alpha",
            "filename": "alpha.pdf",
            "ext": "pdf",
            "size": 120000,
            "mode": "two_stage",
            "state": "done",
            "page_count": 2,
            "pages_done": 2,
            "word_count": 180,
            "char_count": 1100,
            "source": "web",
            "created_at": time.time() - 120,
            "updated_at": time.time() - 100,
        },
        {
            "id": "doc-beta",
            "title": "Invoice Beta",
            "filename": "beta.jpg",
            "ext": "jpg",
            "size": 54000,
            "mode": "two_stage",
            "state": "done",
            "page_count": 1,
            "pages_done": 1,
            "word_count": 45,
            "char_count": 300,
            "source": "kindle",
            "created_at": time.time() - 600,
            "updated_at": time.time() - 590,
        },
    ],
    "md": {
        "doc-alpha": "# Field Manual Alpha\n\nSection 1 covers calibration.\n\n| Step | Value |\n| --- | --- |\n| Warmup | 0.9s |\n| Page | 1.4s |\n",
        "doc-beta": "# Invoice Beta\n\nTotal due: **$93.00**\n",
    },
}
SEEN = []
PNG_BYTES = tiny_png()


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def _reply(self, code, body, ctype="application/json"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _auth(self):
        return self.headers.get("Authorization", "") == "Bearer " + KEY

    def do_GET(self):
        SEEN.append(("GET", self.path, self.headers.get("Authorization", "")))
        if not STATE["up"]:
            self._reply(503, b'{"detail":"down"}')
            return
        if not self._auth():
            self._reply(401, b'{"detail":"bad key"}')
            return
        path = self.path.split("?", 1)[0]
        if path == "/ocr/docs":
            self._reply(200, json.dumps({"docs": STATE["docs"], "available": True}).encode())
        elif path.startswith("/ocr/docs/") and path.endswith("/markdown"):
            did = path.split("/")[3]
            md = STATE["md"].get(did)
            if md is None:
                self._reply(404, b'{"detail":"missing"}')
            else:
                self._reply(200, md.encode("utf-8"), "text/markdown; charset=utf-8")
        elif path.startswith("/ocr/docs/") and "/pages/" in path:
            self._reply(200, PNG_BYTES, "image/png")
        else:
            self._reply(404, b'{"detail":"not found"}')

    def do_DELETE(self):
        SEEN.append(("DELETE", self.path, self.headers.get("Authorization", "")))
        if not self._auth():
            self._reply(401, b'{"detail":"bad key"}')
            return
        did = self.path.split("/")[3]
        STATE["docs"] = [d for d in STATE["docs"] if d["id"] != did]
        self._reply(200, b'{"ok":true}')


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
threading.Thread(target=srv.serve_forever, daemon=True).start()
PORT = srv.server_address[1]
TMP = tempfile.mkdtemp(prefix="ocr-test-")


def make_secrets():
    sec = os.path.join(TMP, "sec")
    os.makedirs(os.path.join(sec, "grants"), mode=0o700, exist_ok=True)
    with open(os.path.join(sec, "llm.env"), "w") as f:
        f.write("STUDIO_URL=http://127.0.0.1:%d\nAPI_KEY=%s\n" % (PORT, KEY))
    os.chmod(os.path.join(sec, "llm.env"), 0o600)
    with open(os.path.join(sec, "grants", "ocr"), "w") as f:
        f.write("keys=llm.env:API_KEY\nhost=api.abvstudio.net 127.0.0.1\n")
    return sec


def differ(a, b):
    return png_rows(a) != png_rows(b)


def wait_for(fn, secs=8.0):
    t = time.time()
    while time.time() - t < secs:
        if fn():
            return True
        time.sleep(0.15)
    return False


try:
    sec = make_secrets()
    env = {"CYBERSLATE_SECRETS": sec, "CYBERSLATE_FAKE_IP": "192.168.1.9"}
    s = Slate("ocr", host=host, env=env, wait=2.0)
    try:
        wait_for(lambda: os.path.isfile(os.path.join(s.home, "ocr", "docs.json")))
        time.sleep(0.5)
        home_png = os.path.join(TMP, "home.png")
        s.shot(home_png)
        got_list = [x for x in SEEN if x[0] == "GET" and x[1] == "/ocr/docs"]
        check("fetched /ocr/docs with Bearer key", bool(got_list) and got_list[0][2] == "Bearer " + KEY, SEEN)
        log_path = os.path.join(s.home, "logs", "pyapp-ocr.txt")
        log_txt = (open(log_path).read() if os.path.exists(log_path) else "") + s.logtext()
        check("key never appears in app log", KEY not in log_txt)
        check("docs.json cached on disk", os.path.isfile(os.path.join(s.home, "ocr", "docs.json")))

        # Tap first document row (LIST_TOP=214, ROW_H=112 -> row 0 mid ~260)
        s.tap(360, 260, wait=0.4)
        wait_for(lambda: os.path.isfile(os.path.join(s.home, "ocr", "md", "doc-alpha.md")))
        time.sleep(0.4)
        reader_png = os.path.join(TMP, "reader.png")
        s.shot(reader_png)
        got_md = [x for x in SEEN if x[1] == "/ocr/docs/doc-alpha/markdown"]
        check("tapping doc fetched Markdown", bool(got_md) and differ(home_png, reader_png), SEEN)
        check("Markdown cached locally", os.path.isfile(os.path.join(s.home, "ocr", "md", "doc-alpha.md")))

        # Tap Pages button (bottom left: x=MARGIN+60 ~96, y=DH-74+30 ~970)
        s.tap(96, 970, wait=0.4)
        wait_for(lambda: any("/pages/1.jpg" in x[1] for x in SEEN))
        time.sleep(0.4)
        pages_png = os.path.join(TMP, "pages.png")
        s.shot(pages_png)
        got_pg = [x for x in SEEN if "/pages/1.jpg" in x[1]]
        check("tapping Pages fetched e-ink page image", bool(got_pg) and differ(reader_png, pages_png), SEEN)

        # Return to reader (top-left Back chevron '<' at x=40, y=44)
        s.tap(40, 44, wait=0.6)

        # Tap trash button (bottom right: x=DW-MARGIN-36 ~686, y=970) -> opens Confirm, must NOT delete yet
        s.tap(686, 970, wait=0.6)
        confirm_png = os.path.join(TMP, "confirm.png")
        s.shot(confirm_png)
        del_before = [x for x in SEEN if x[0] == "DELETE"]
        check("single tap on trash opens Confirm without deleting", not del_before and differ(reader_png, confirm_png))

        # Confirm delete (card y=250, h=330 -> Delete button at x=389..649, y=458..546 -> mid (520, 502))
        s.tap(520, 502, wait=0.6)
        wait_for(lambda: any(x[0] == "DELETE" and "/doc-alpha" in x[1] for x in SEEN))
        del_after = [x for x in SEEN if x[0] == "DELETE" and "/doc-alpha" in x[1]]
        check("confirming dialog sends DELETE /ocr/docs/doc-alpha", bool(del_after), SEEN)

        # Open remaining doc-beta to cache it before offline check (wait for "Deleted" toast to clear)
        time.sleep(2.2)
        s.tap(360, 260, wait=0.5)
        wait_for(lambda: os.path.isfile(os.path.join(s.home, "ocr", "md", "doc-beta.md")))
        check("second doc cached before offline check", os.path.isfile(os.path.join(s.home, "ocr", "md", "doc-beta.md")))

        s2_home = os.path.join(TMP, "offline-home")
        shutil.copytree(s.home, s2_home, symlinks=True)
    finally:
        s.close()

    STATE["up"] = False
    s2 = Slate("ocr", host=host, seed=s2_home, env=env, wait=1.8)
    try:
        off_home = os.path.join(TMP, "offline-home.png")
        s2.shot(off_home)
        s2.tap(360, 260, wait=0.7)
        off_reader = os.path.join(TMP, "offline-reader.png")
        s2.shot(off_reader)
        check("offline reopen still opens cached Markdown", differ(off_home, off_reader))
    finally:
        s2.close()
finally:
    srv.shutdown()
    shutil.rmtree(TMP, ignore_errors=True)

print("ocr-test: " + ("ok" if all(ok) else "FAILED"))
sys.exit(0 if all(ok) else 1)
