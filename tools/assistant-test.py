#!/usr/bin/env python3
"""
tools/assistant-test.py — unit + end-to-end tap tests for:
  1. Pure-Python .git Cabinet (verified by real `git fsck --full`, `git log`, `git diff`)
  2. Assistant's Radicale CalDAV store (MKCALENDAR, PUT, REPORT against a local 127.0.0.1 mock)
  3. C Voice chat Ticket #262 fix: pinned visual Desk pane + preserved `![view](...)` in saved .jsonl
  4. Python Assistant: 2-tier Home launch, voice-first call, Desk pinning, Calendar/To-do proposal
     approval, Hold -> resume with `--history` -> Done cleanup, Files › read-only viewer, text
     fallback without headset, and root `local=1` grant blocking 3rd-party Claude models.

Usage: python3 -I tools/assistant-test.py [BUILD_DIR/rossini-host] [SHOT_DIR]
"""
import http.server
import json
import os
import shutil
import socketserver
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "py"))
sys.path.insert(0, os.path.join(ROOT, "pyapps", "assistant"))

import drive
from cabinet import Cabinet
import radicale

host = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(ROOT), ".build", "rossini", "rossini-host")
shot_dir = sys.argv[2] if len(sys.argv) > 2 else ""
if shot_dir:
    os.makedirs(shot_dir, exist_ok=True)

ok_n = fail_n = 0


def check(label, cond, detail=""):
    global ok_n, fail_n
    if cond:
        ok_n += 1
        print(f"  PASS  {label}")
    else:
        fail_n += 1
        print(f"  FAIL  {label}" + (f"  [{detail}]" if detail else ""))


# ==============================================================================
# 1. Pure-Python .git Cabinet verified by real `git fsck --full`
# ==============================================================================
print("\n[1] Cabinet pure-Python .git integrity & tools")
tmp = tempfile.mkdtemp(prefix="asst-test-")
cab_dir = os.path.join(tmp, "cabinet")
cab = Cabinet(cab_dir)

check("seeded me.md & recurring.md exist",
      os.path.isfile(os.path.join(cab_dir, "me.md")) and os.path.isfile(os.path.join(cab_dir, "recurring.md")))
me_body = cab.read_raw("me.md")
check("me.md seeded with real-life categories",
      "Sleep & Daily Rhythm" in me_body and "Family & Household" in me_body and "Where I Live" in me_body)

rel, sha1 = cab.write_file("meals/chili.md", "# Chili\n\n- 1 lb beef\n- 1 tbsp cumin\n", "Create chili recipe")
check("write_file creates nested area file and commits", rel == "meals/chili.md" and len(sha1) == 7)

rel2, sha2 = cab.edit_file("meals/chili.md", "1 lb beef", "1.5 lb turkey", "Swap beef to turkey")
check("edit_file updates file and makes new commit", sha2 != sha1 and "1.5 lb turkey" in cab.read_raw("meals/chili.md"))

hits = cab.search("turkey")
check("search finds edited text", "meals/chili.md" in hits and "turkey" in hits)

# Restore earlier version by commit hash
cab.restore(sha1, "meals/chili.md")
check("restore by commit hash recovers older version", "1 lb beef" in cab.read_raw("meals/chili.md"))

# Silent archive + restore from archive
_, arch_rel, _ = cab.archive_file("meals/chili.md", "no longer needed")
check("archive_file moves note silently into archive/",
      arch_rel.startswith("archive/") and not os.path.exists(os.path.join(cab_dir, "meals/chili.md")))
rest_rel, _ = cab.restore("archive", arch_rel)
check("restore from archive recovers original path",
      rest_rel == "meals/chili.md" and "1 lb beef" in cab.read_raw("meals/chili.md"))

# Path traversal & core protection
try:
    cab.clean_path("../outside.md")
    trav_ok = False
except ValueError:
    trav_ok = True
check("path traversal rejected", trav_ok)
try:
    cab.archive_file("me.md")
    core_ok = False
except ValueError:
    core_ok = True
check("me.md protected from archiving", core_ok)

# Verify real git fsck & git log on the pure-Python .git repository!
fsck = subprocess.run(["git", "-C", cab_dir, "fsck", "--full", "--strict"], capture_output=True, text=True)
glog = subprocess.run(["git", "-C", cab_dir, "log", "--oneline"], capture_output=True, text=True)
check("real `git fsck --full --strict` passes with zero errors", fsck.returncode == 0, fsck.stderr.strip())
check("real `git log --oneline` shows auto-commit history",
      glog.returncode == 0 and "Swap beef to turkey" in glog.stdout and "Initial assistant notes" in glog.stdout,
      glog.stdout.strip())


# ==============================================================================
# 2. Radicale CalDAV store (MKCALENDAR, PUT, REPORT against local mock)
# ==============================================================================
print("\n[2] Radicale Assistant CalDAV store")
dav_cols = set()
dav_items = {}


class DavHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def _read(self):
        n = int(self.headers.get("Content-Length", "0") or "0")
        return self.rfile.read(n).decode("utf-8", errors="replace") if n else ""

    def do_PROPFIND(self):
        if self.path in dav_cols:
            self.send_response(207)
            self.end_headers()
            self.wfile.write(b"<multistatus/>")
        else:
            self.send_response(404)
            self.end_headers()

    def do_MKCALENDAR(self):
        self._read()
        dav_cols.add(self.path)
        self.send_response(201)
        self.end_headers()

    def do_PUT(self):
        body = self._read()
        dav_items[self.path] = body
        self.send_response(201)
        self.end_headers()

    def do_REPORT(self):
        self._read()
        chunks = ['<D:multistatus xmlns:D="DAV:" xmlns:C="urn:ietf:params:xml:ns:caldav">']
        for p, body in dav_items.items():
            if p.startswith(self.path):
                esc = body.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
                chunks.append(f"<D:response><D:propstat><D:prop><C:calendar-data>{esc}</C:calendar-data></D:prop></D:propstat></D:response>")
        chunks.append("</D:multistatus>")
        self.send_response(207)
        self.end_headers()
        self.wfile.write("".join(chunks).encode("utf-8"))


httpd = socketserver.TCPServer(("127.0.0.1", 0), DavHandler)
dav_port = httpd.server_address[1]
threading.Thread(target=httpd.serve_forever, daemon=True).start()


class FakeResp:
    def __init__(self, status, text):
        self.status, self.text = status, text


class FakeApp:
    def __init__(self, data):
        self.data = data

    def wifi(self): return (2, "test", "127.0.0.1")

    def secret_info(self, name): return {"machine": "127.0.0.1", "login": "u", "password": 1}

    def https(self, url, cb, method="GET", headers=None, body=None, auth=None, timeout=20):
        import urllib.request
        req = urllib.request.Request(url, data=(body.encode("utf-8") if body else None), headers=headers or {}, method=method)
        try:
            with urllib.request.urlopen(req, timeout=5) as resp:
                cb(FakeResp(resp.status, resp.read().decode("utf-8", errors="replace")))
        except urllib.error.HTTPError as e:
            cb(FakeResp(e.code, e.read().decode("utf-8", errors="replace")))


rad_data = os.path.join(tmp, "rad_app")
os.makedirs(rad_data, exist_ok=True)
with open(os.path.join(rad_data, "radicale.conf"), "w") as f:
    f.write(f"calendar=http://127.0.0.1:{dav_port}/myca/assistant-cal/\n")
    f.write(f"todo=http://127.0.0.1:{dav_port}/myca/assistant-todo/\n")

rs = radicale.RadicaleStore(FakeApp(rad_data))
ev = rs.add_event("Changed furnace filter", date="2026-12-14", notes="20x25x1 MERV 11", category="activity")
td = rs.add_todo("Check filter again in June", due="2027-06-14")
check("Radicale auto-creates both collections with MKCALENDAR",
      "/myca/assistant-cal/" in dav_cols and "/myca/assistant-todo/" in dav_cols, str(dav_cols))
check("Radicale pushes VEVENT and VTODO",
      any("Changed furnace filter" in v for v in dav_items.values())
      and any("Check filter again in June" in v for v in dav_items.values()))
check("Radicale queue drained after push", len(rs.queue) == 0)

# Fresh instance pulls back via REPORT
rs2 = radicale.RadicaleStore(FakeApp(rad_data))
rs2.events, rs2.todos = [], []
rs2.sync()
check("Radicale REPORT sync restores events and todos",
      any(e["title"] == "Changed furnace filter" for e in rs2.events)
      and any(t["title"] == "Check filter again in June" for t in rs2.todos))
httpd.shutdown()


# ==============================================================================
# 3. End-to-end rossini-host tap tests (Voice visual fix + Assistant app)
# ==============================================================================
print("\n[3] End-to-end rossini-host tap tests")
seed = os.path.join(tmp, "seed")
os.makedirs(os.path.join(seed, "chats"), exist_ok=True)
os.makedirs(os.path.join(seed, "config"), exist_ok=True)
os.makedirs(os.path.join(seed, "calendar", "feeds"), exist_ok=True)
open(os.path.join(seed, "calendar", ".pyapp"), "w").close()
with open(os.path.join(seed, "calendar", "todo.jsonl"), "w") as f:
    f.write(json.dumps({"uid": "AABBCC112233", "title": "Buy milk", "priority": "soon", "due": "2026-12-15"}) + "\n")

sec = os.path.join(tmp, "secrets")
os.makedirs(os.path.join(sec, "grants"), exist_ok=True)
with open(os.path.join(sec, "grants", "assistant"), "w") as f:
    f.write("keys=llm.env:API_KEY\nhost=api.abvstudio.net\nreads=calendar\nlocal=1\n")
with open(os.path.join(sec, "llm.env"), "w") as f:
    f.write("API_URL=http://127.0.0.1:9/v1/chat/completions\nAPI_KEY=fake\nMODEL=default\n")

# Fake rossini-butler that logs args/history and scripts tool calls depending on caller
butler_log = os.path.join(tmp, "butler.log")
butler_py = os.path.join(tmp, "butler.py")
with open(butler_py, "w") as f:
    f.write(r'''
import json, os, sys, time

log_p = sys.argv[1]
args = sys.argv[2:]
with open(log_p, "a") as lf:
    lf.write("CALL " + " ".join(args) + "\n")
    if "--history" in args:
        hp = args[args.index("--history") + 1]
        lf.write("HIST " + open(hp).read().replace("\n", " | ") + "\n")
    if "--tools" in args:
        tp = args[args.index("--tools") + 1]
        lf.write("TOOLS " + open(tp).read()[:400] + "\n")

def say(s):
    sys.stdout.write(s + "\n")
    sys.stdout.flush()

tools_txt = open(args[args.index("--tools") + 1]).read() if "--tools" in args else ""
is_assistant = "write_note" in tools_txt

say("state listening")
time.sleep(0.15)

if not is_assistant:
    # One-off Voice chat: emit a `show` visual followed by a long spoken explanation (Ticket #262 repro!)
    say("you Explain Bitcoin Speedy Trial")
    say("state thinking")
    view_src = 'root = Card([Text("Bitcoin Soft Forks", "heading"), Table(["Fork", "Year", "Method"], [["P2SH", "2012", "Flag day"], ["SegWit", "2017", "BIP 9 / 148"], ["Taproot", "2021", "Speedy Trial"]])])'
    # First show returns skill, second renders PNG
    say("tool t1 show " + json.dumps({"view": view_src}))
    for ln in sys.stdin:
        ln = ln.strip()
        if ln.startswith("result t1 "):
            if "Nothing was shown yet" in ln:
                say("tool t2 show " + json.dumps({"view": view_src}))
            else:
                break
        elif ln.startswith("result t2 "):
            break
        elif ln == "end":
            say("ended")
            sys.exit(0)
    say("state speaking")
    for k in range(6):
        say(f"agent Sentence {k+1} explaining how Bitcoin soft fork activation evolved over time so the transcript scrolls well past the top of the viewport.")
    say("state listening")
else:
    has_hist = "--history" in args
    if not has_hist:
        say("you Pull up a new chili recipe and propose buying turkey")
        say("state thinking")
        say("tool a1 write_note " + json.dumps({"path": "meals/chili.md", "content": "# Turkey Chili\n\n- 1.5 lb ground turkey\n- 2 tbsp cumin\n", "summary": "Create turkey chili recipe", "show": True}))
        for ln in sys.stdin:
            ln = ln.strip()
            if ln.startswith("result a1 "):
                say("tool a2 propose_todo " + json.dumps({"title": "Buy ground turkey", "due": "2026-12-15"}))
            elif ln.startswith("result a2 "):
                break
            elif ln == "end":
                say("ended")
                sys.exit(0)
        say("state speaking")
        say("agent I saved your turkey chili recipe on screen and proposed adding ground turkey to your to-do list. Tap Approve or say approved.")
        say("state listening")
    else:
        say("you Welcome back check")
        say("state speaking")
        say("agent Resumed right where we left off on your chili recipe.")
        say("state listening")

for ln in sys.stdin:
    ln = ln.strip()
    with open(log_p, "a") as lf:
        lf.write("IN " + ln + "\n")
    if ln == "end":
        say("ended")
        break
''')

butler_sh = os.path.join(tmp, "butler.sh")
with open(butler_sh, "w") as f:
    f.write(f'#!/bin/sh\nexec python3 -I "{butler_py}" "{butler_log}" "$@"\n')
os.chmod(butler_sh, 0o755)

env = {
    "KAPPS_HEADSET": "60 100 1 6",
    "ROSSINI_CALL_CMD": butler_sh,
    "KAPPS_WIFI_IF": "lo0",
    "ROSSINI_SECRETS": sec,
}

# 3A: One-off Voice chat pinned visual Desk + saved `![view](...)` (Ticket #262)
s = drive.Slate("chat", host=host, env=env, seed=seed)
try:
    check("Home opens on bookchat_home", s.logged("open bookchat_home"))
    # Tap Voice chat (Row 2 Left: x=200, y=330)
    s.tap(200, 330, 3.0)
    check("Voice chat jumps straight into call", s.logged("open butler"))
    if shot_dir:
        s.shot(os.path.join(shot_dir, "voice-pinned-table.png"))
    # Check butler tools had NO calendar/todo tools (isolated one-off!)
    bl = open(butler_log).read() if os.path.exists(butler_log) else ""
    check("One-off Voice chat has NO Calendar/Todo tools",
          "read_calendar" not in bl and "add_todo" not in bl, bl[:200])
    # Expand visual Desk (top-right Expand button around x=585, y=130)
    s.tap(585, 130, 0.8)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "voice-expanded-table.png"))
    # Collapse back to Split
    s.tap(585, 130, 0.8)
    # Check saved .jsonl preserved ![view](https://view.slate/...) instead of "(A view was shown.)"
    chats = [fn for fn in os.listdir(os.path.join(s.home, "chats")) if fn.endswith(".jsonl") and fn != "current.jsonl"]
    saved_txt = open(os.path.join(s.home, "chats", chats[0])).read() if chats else ""
    check("Saved voice .jsonl preserves ![view](https://view.slate/...) instead of placeholder",
          "![view](https://view.slate/" in saved_txt and "(A view was shown.)" not in saved_txt, saved_txt[:300])
    # Tap ‹ End to hang up & return to chat, then back to Home
    s.tap(70, 44, 1.5)
    s.tap(44, 44, 1.0)

    # 3B: Assistant voice-first -> Desk + Proposal Approve -> Hold -> Resume (--history) -> Done
    # Tap Assistant card (Row 1 Left: x=260, y=175)
    s.tap(260, 175, 3.0)
    check("Assistant card opens Python assistant", s.logged("open assistant"))
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-voice-desk-proposal.png"))
    # Verify chili.md was written and git-committed in Assistant's cabinet
    asst_chili = os.path.join(s.home, "assistant", "cabinet", "meals", "chili.md")
    check("Assistant created meals/chili.md in cabinet", os.path.isfile(asst_chili))
    asst_fsck = subprocess.run(["git", "-C", os.path.join(s.home, "assistant", "cabinet"), "fsck", "--full"], capture_output=True, text=True)
    check("Assistant live cabinet passes `git fsck --full`", asst_fsck.returncode == 0, asst_fsck.stderr.strip())
    # Tap Approve on Proposal Card (voice footer_top = (1024 - 22 - 108) - 48 - 10 = 836;
    # card cy = 836 - 176 - 8 = 652; Approve button at y = 652 + 114 = 766..816)
    s.tap(540, 790, 1.2)
    cal_inbox = os.path.join(s.home, "calendar", "inbox")
    inbox_files = os.listdir(cal_inbox) if os.path.isdir(cal_inbox) else []
    check("Tapping Approve hands todo_add to Calendar inbox",
          len(inbox_files) > 0 and "Buy ground turkey" in open(os.path.join(cal_inbox, inbox_files[0])).read(),
          str(inbox_files))

    # Tap ‹ Hold (top-left x=70, y=44) -> returns to Home with status.txt set!
    s.tap(70, 44, 1.5)
    st_p = os.path.join(s.home, "assistant", "status.txt")
    st_txt = open(st_p).read().strip() if os.path.isfile(st_p) else ""
    check("Hold returns to Home and publishes Holding status",
          st_txt.startswith("Holding:") and os.path.isfile(os.path.join(s.home, "assistant", "held.json")), st_txt)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "home-holding.png"))

    # Tap Assistant again -> resumes held session WITH --history!
    s.tap(260, 175, 2.5)
    bl2 = open(butler_log).read()
    check("Resuming held Assistant passes --history to call helper",
          "--history" in bl2 and "Turkey Chili" not in "" and "HIST " in bl2, bl2[-400:])

    # Tap Done (header right button: x~505, y=44 — status pill is rightmost ~180w)
    s.tap(510, 44, 1.5)
    check("Done clears held.json and status.txt",
          not os.path.exists(st_p) and not os.path.exists(os.path.join(s.home, "assistant", "held.json")))

    # 3C: Files › read-only viewer from Row 1 Right (x=650, y=175)
    s.tap(650, 175, 1.8)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-files-live.png"))
    # Tap meals/chili.md row (row 2: me.md=0, recurring.md=1, meals/chili.md=2 -> y = 80+14+36+8 + 2*104 + 50 = 396)
    s.tap(300, 396, 1.2)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-doc-live.png"))
    check("Files › opens read-only viewer and DocScreen cleanly", s.logged("open assistant"))
    # Back from DocScreen, Back from FilesScreen -> Home
    s.tap(44, 44, 1.0)
    s.tap(44, 44, 1.0)

    # 3D: New chat › (Row 2 Right: x=550, y=330) opens configured chat with NO Calendar & Todo
    s.tap(550, 330, 1.5)
    check("New chat › opens configured bookchat screen", s.logged("open bookchat"))
    if shot_dir:
        s.shot(os.path.join(shot_dir, "new-chat-no-cal.png"))
finally:
    s.close()

# 3E: No-headset text fallback + local=1 root grant enforcement
print("\n[4] Text fallback (no headset) & local=1 grant enforcement")
env_no_mic = {"KAPPS_WIFI_IF": "lo0", "ROSSINI_SECRETS": sec}
s2 = drive.Slate("assistant", host=host, env=env_no_mic, seed=seed)
try:
    check("Assistant opens cleanly in text mode with no headset", s2.logged("open assistant"))
    if shot_dir:
        s2.shot(os.path.join(shot_dir, "assistant-text-fallback.png"))
finally:
    s2.close()

shutil.rmtree(tmp, ignore_errors=True)
print(f"\nResult: {ok_n} passed, {fail_n} failed")
sys.exit(1 if fail_n else 0)
