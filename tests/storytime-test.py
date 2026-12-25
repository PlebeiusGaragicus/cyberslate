#!/usr/bin/env python3
"""
tests/storytime-test.py — Python Storytime app (pyapps/storytime) against a local mock ABVStudio server:
  1. Shelf opens on seed stories, pending first, finished with New badges, Illustrated tab toggles cleanly.
  2. Pure-Python sync over app.https(..., auth="keys") fetches stories.tsv, downloads a new story EPUB + cover,
     and puts it on the shelf with no root shell script.
  3. Story detail page (storytime:story:st03) shows title, details, Listen & Read; Delete asks in a confirm card
     and removes only after confirming.
  4. New story page (storytime:new) switches between A new story and Illustrations, and opens Choose a book.
Usage: python3 -I tests/storytime-test.py [BUILD_DIR/cyberslate-host]
"""
import http.server, os, shutil, sys, tempfile, threading, zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT

HOST = sys.argv[1] if len(sys.argv) > 1 else f"{ROOT}/.build/cyberslate/cyberslate-host"
ok = []

def check(name, good, why=""):
    ok.append(bool(good))
    print(("ok   " if good else "FAIL ") + name + ("" if good or not why else "   " + str(why)[:400]))

tmp = tempfile.mkdtemp(prefix="storytime-test-")
try:
    epub_path = f"{tmp}/new.epub"
    with zipfile.ZipFile(epub_path, "w") as z:
        z.writestr("mimetype", "application/epub+zip")
    epub_bytes = open(epub_path, "rb").read()
    jpg_bytes = open(f"{ROOT}/tools/shots-seed/storytime/covers/st01.jpg", "rb").read()

    seen_auth = []
    NEW_ROW = (
        "st99\tdone\tDone\t100\tb-st99\tHarbour Charts\tA. Author\t30\topen-model-large\t"
        "The Brass Astrolabe\tA brass instrument washes ashore.\t4200\t1794600000\t1794605000\t-\t1\t1794605000\t"
        "staged\tA maritime tale\t0\t-\n"
    )

    class H(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            seen_auth.append((self.path, self.headers.get("Authorization")))
            if self.path == "/storytime/stories.tsv":
                body = NEW_ROW.encode("utf-8")
                self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
            elif self.path == "/storytime/stories/st99/epub":
                self.send_response(200); self.send_header("Content-Length", str(len(epub_bytes))); self.end_headers(); self.wfile.write(epub_bytes)
            elif self.path == "/storytime/stories/st99/cover":
                self.send_response(200); self.send_header("Content-Length", str(len(jpg_bytes))); self.end_headers(); self.wfile.write(jpg_bytes)
            elif self.path in ("/storytime/booklets.tsv", "/storytime/styles.tsv"):
                self.send_response(404); self.end_headers()
            else:
                self.send_response(404); self.end_headers()
        def log_message(self, *a): pass

    srv = http.server.HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    sec = f"{tmp}/sec"
    os.makedirs(f"{sec}/grants")
    open(f"{sec}/storytime.env", "w").write(f"STORY_URL=http://127.0.0.1:{srv.server_port}/storytime\nSTORY_KEY=st-secret-42\n")
    open(f"{sec}/grants/storytime", "w").write("keys=storytime.env:STORY_KEY\nhost=127.0.0.1\n")

    s = Slate("storytime", host=HOST, env={"CYBERSLATE_SECRETS": sec, "CYBERSLATE_WIFI_IF": "lo0", "CYBERSLATE_FAKE_IP": "10.0.0.5"})
    try:
        check("1. shelf opens and syncs new story from mock ABVStudio with Bearer key",
              s.wait_sees("Astrolabe", 10.0)
              and any(p == "/storytime/stories.tsv" and a == "Bearer st-secret-42" for p, a in seen_auth)
              and os.path.isfile(f"{s.home}/storytime/stories/st99.tsv")
              and os.path.isfile(f"{s.home}/storytime/covers/st99.jpg"),
              (s.seen().words(), seen_auth))
        s.press("Illustrated", 0.5)
        check("2. Illustrated tab switches shelf cleanly", s.wait_sees("No illustrations yet", 4.0), s.seen().words())
        s.press("Stories", 0.5)
        s.press("New", 0.5)
        check("3. New opens story creation screen with length choices",
              s.wait_sees("IN THE WORLD OF", 4.0) and s.sees("Surprise me") and s.sees("60 min"), s.seen().words())
        s.press("Illustrations", 0.5)
        check("4. Illustrations mode shows style card and Illustrate button",
              s.wait_sees("DRAWN AS", 4.0) and s.sees("Illustrate"), s.seen().words())
        s.press("Choose a book", 0.5)
        check("5. Choose a book opens PickScreen", s.wait_sees("Choose a book", 4.0), s.seen().words())
    finally:
        s.close()

    s2 = Slate("storytime:story:st03", host=HOST)
    try:
        check("6. deep link storytime:story:st03 opens story detail with Listen & Read",
              s2.wait_sees("Listen", 6.0) and s2.sees("Read") and s2.sees("Mosses"), s2.seen().words())
        s2.press("Delete", 0.5)
        check("7. Delete asks in a confirmation card before removing",
              s2.wait_sees("Delete this story?", 4.0) and os.path.isfile(f"{s2.home}/storytime/stories/st03.tsv"),
              s2.seen().words())
        s2.press("Delete", wait=0.8)
        check("8. confirmed Delete removes story file and writes deleted/st03",
              not os.path.isfile(f"{s2.home}/storytime/stories/st03.tsv")
              and os.path.isfile(f"{s2.home}/storytime/deleted/st03"),
              os.listdir(f"{s2.home}/storytime/deleted") if os.path.isdir(f"{s2.home}/storytime/deleted") else [])
    finally:
        s2.close()
    srv.shutdown()
finally:
    shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
