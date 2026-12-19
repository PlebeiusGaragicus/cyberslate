#!/usr/bin/env python3
"""
tests/assistant-test.py — unit + end-to-end tap tests for:
  1. Pure-Python .git Cabinet (verified by real `git fsck --full`, `git log`, timezone check)
  2. Assistant's Radicale CalDAV store (MKCALENDAR, PUT, REPORT, serialized flush queue)
  3. C Voice chat: multi-visual Show/Hide Desk (`‹ 1/N ›`, hidden bar, context cue) + live partial + saved-audio glyph
  4. Python Assistant: silent save badges (NO markdown popup on write_note/edit_note), multi-visual Show/Hide + context
     cue, live partial & saved-audio offline card + retry, header voice/speed dropdown, silent Back hold -> resume with
     `--history` -> `+` Confirm fresh chat, Files › without ghost voice call, and no-headset text fallback.

Usage: python3 -I tests/assistant-test.py [BUILD_DIR/cyberslate-host] [SHOT_DIR]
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
sys.path.insert(0, os.path.join(ROOT, "tests"))
sys.path.insert(0, os.path.join(ROOT, "py"))
sys.path.insert(0, os.path.join(ROOT, "pyapps", "assistant"))

import drive
from cabinet import Cabinet
import prompts
import radicale

host = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(ROOT), ".build", "cyberslate", "cyberslate-host")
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

# Verify show_note was removed and ticket tools are strictly read/create only
tnames = [t["name"] for t in prompts.tool_specs(voice=True)]
check("show_note tool removed (no markdown viewer popups)", "show_note" not in tnames and "show_visual" in tnames)
check("ticket tools are read_tickets + create_ticket only (no edit/delete)",
      "read_tickets" in tnames and "create_ticket" in tnames
      and not any(k in tnames for k in ("edit_ticket", "update_ticket", "delete_ticket", "close_ticket")))

# Verify real git fsck & git log on the pure-Python .git repository + accurate local tz
fsck = subprocess.run(["git", "-C", cab_dir, "fsck", "--full", "--strict"], capture_output=True, text=True)
glog = subprocess.run(["git", "-C", cab_dir, "log", "--format=%ai %s"], capture_output=True, text=True)
lt_off = int(getattr(time.localtime(), "tm_gmtoff", -time.timezone))
exp_tz = f"{'+' if lt_off >= 0 else '-'}{abs(lt_off)//3600:02d}{(abs(lt_off)%3600)//60:02d}"
check("real `git fsck --full --strict` passes with zero errors", fsck.returncode == 0, fsck.stderr.strip())
check("real `git log` has accurate local timezone offset",
      glog.returncode == 0 and exp_tz in glog.stdout and "Swap beef to turkey" in glog.stdout,
      glog.stdout.splitlines()[0] if glog.stdout else "")


# ==============================================================================
# 2. Radicale CalDAV store (MKCALENDAR, PUT, REPORT against local mock)
# ==============================================================================
print("\n[2] Radicale Assistant CalDAV store")
dav_cols = set()
dav_items = {}
put_count = {}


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
        put_count[self.path] = put_count.get(self.path, 0) + 1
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
rs.add_event("Changed furnace filter", date="2026-12-14", notes="20x25x1 MERV 11", category="activity")
rs.add_todo("Check filter again in June", due="2027-06-14")
check("Radicale auto-creates both collections with MKCALENDAR",
      "/myca/assistant-cal/" in dav_cols and "/myca/assistant-todo/" in dav_cols, str(dav_cols))
check("Radicale pushes VEVENT and VTODO once each (no duplicate PUTs)",
      all(c == 1 for c in put_count.values()) and len(put_count) == 2, str(put_count))
check("Radicale queue drained after push", len(rs.queue) == 0)

rs2 = radicale.RadicaleStore(FakeApp(rad_data))
rs2.events, rs2.todos = [], []
rs2.sync()
check("Radicale REPORT sync restores events and todos",
      any(e["title"] == "Changed furnace filter" for e in rs2.events)
      and any(t["title"] == "Check filter again in June" for t in rs2.todos))
httpd.shutdown()


# ==============================================================================
# 3. End-to-end cyberslate-host tap tests
# ==============================================================================
print("\n[3] End-to-end cyberslate-host tap tests")
seed = os.path.join(tmp, "seed")
os.makedirs(os.path.join(seed, "chats"), exist_ok=True)
os.makedirs(os.path.join(seed, "config"), exist_ok=True)
os.makedirs(os.path.join(seed, "calendar", "feeds"), exist_ok=True)
open(os.path.join(seed, "calendar", ".pyapp"), "w").close()
with open(os.path.join(seed, "calendar", "todo.jsonl"), "w") as f:
    f.write(json.dumps({"uid": "AABBCC112233", "title": "Buy milk", "priority": "soon", "due": "2026-12-15"}) + "\n")
os.makedirs(os.path.join(seed, "vibecode"), exist_ok=True)
with open(os.path.join(seed, "vibecode", ".last"), "w") as f:
    f.write("42\n")
with open(os.path.join(seed, "vibecode", "T-20261214-100000.txt"), "w") as f:
    f.write("number: 41\ncreated: 2026-12-14 10:00 PST\nfrom: chat\nstatus: open\n\nExisting open ticket\n")
with open(os.path.join(seed, "vibecode", "T-20261214-110000.txt"), "w") as f:
    f.write("number: 42\ncreated: 2026-12-14 11:00 PST\nfrom: settings\nstatus: done\n\nExisting done ticket\n")

sec = os.path.join(tmp, "secrets")
os.makedirs(os.path.join(sec, "grants"), exist_ok=True)
with open(os.path.join(sec, "grants", "assistant"), "w") as f:
    f.write("keys=llm.env:API_KEY\nhost=api.abvstudio.net\nreads=calendar\nlocal=1\ntickets=1\n")
with open(os.path.join(sec, "llm.env"), "w") as f:
    f.write("API_URL=http://127.0.0.1:9/v1/chat/completions\nAPI_KEY=fake\nMODEL=default\n")

butler_log = os.path.join(tmp, "butler.log")
butler_py = os.path.join(tmp, "butler.py")
with open(butler_py, "w") as f:
    f.write(r'''
import json, os, sys, threading, time

log_p = sys.argv[1]
args = sys.argv[2:]
ctrl_p = log_p + ".ctrl"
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

def _ctrl_watch():
    pos = 0
    while True:
        try:
            with open(ctrl_p, "r") as cf:
                cf.seek(pos)
                data = cf.read()
                pos = cf.tell()
            for line in data.splitlines():
                if line.strip():
                    say(line.strip())
        except OSError:
            pass
        time.sleep(0.05)

threading.Thread(target=_ctrl_watch, daemon=True).start()

tools_txt = open(args[args.index("--tools") + 1]).read() if "--tools" in args else ""
is_assistant = "write_note" in tools_txt

say("state listening")
time.sleep(0.15)

if not is_assistant:
    # One-off Voice chat: emit 2 visuals so we test multi-visual Show/Hide + saved `![view](...)`
    say("you Explain Bitcoin soft forks and show a bar chart")
    say("state thinking")
    v1 = 'root = Card([Text("Bitcoin Soft Forks", "heading"), Table(["Fork", "Year"], [["SegWit", "2017"], ["Taproot", "2021"]])])'
    v2 = 'root = Card([Text("Block Sizes", "heading"), BarChart(["2017", "2021", "2025"], [1, 2, 4])])'
    say("tool t1 show " + json.dumps({"view": v1}))
    for ln in sys.stdin:
        ln = ln.strip()
        if ln.startswith("result t1 "):
            if "Nothing was shown yet" in ln:
                say("tool t2 show " + json.dumps({"view": v1}))
            else:
                say("tool t3 show " + json.dumps({"view": v2}))
        elif ln.startswith("result t2 "):
            say("tool t3 show " + json.dumps({"view": v2}))
        elif ln.startswith("result t3 "):
            break
        elif ln == "end":
            say("ended")
            sys.exit(0)
    say("state speaking")
    say("agent Here are both charts on screen: the soft fork timeline and the block size comparison.")
    say("state listening")
else:
    has_hist = "--history" in args
    prior_asst = open(log_p).read().count("CALL ") if os.path.exists(log_p) else 0
    if not has_hist and prior_asst <= 2:
        # Test silent write_note (NO desk popup!) + 2 show_visual calls + read/create tickets + 2 concurrent proposals + round ordering + structured hist
        say("partial Pull up a new chili")
        time.sleep(0.12)
        say("you Pull up a new chili recipe, chart macros, and propose buying turkey")
        say("hist " + json.dumps({"role": "user", "content": "Pull up a new chili recipe, chart macros, and propose buying turkey"}))
        say("state thinking")
        say("turn_seg 1")
        say("agent Let me save that recipe and check your tickets")
        say("tool_round 1")
        say("tool a1 write_note " + json.dumps({"path": "meals/chili.md", "content": "# Turkey Chili\n\n- 1.5 lb ground turkey\n- 2 tbsp cumin\n", "summary": "Create turkey chili recipe"}))
        v1 = 'root = Card([Text("Chili Macros", "heading"), BarChart(["Protein", "Carbs", "Fat"], [42, 28, 12])])'
        v2 = 'root = Card([Text("Batch Scaling", "heading"), Table(["Size", "Turkey"], [["Home", "1.5 lb"], ["Station", "2.25 lb"]])])'
        for ln in sys.stdin:
            ln = ln.strip()
            with open(log_p, "a") as lf:
                lf.write("RES " + ln + "\n")
            if ln.startswith("result a1 "):
                say("tool a2 show_visual " + json.dumps({"title": "Chili Macros", "view": v1}))
            elif ln.startswith("result a2 "):
                say("tool a3 show_visual " + json.dumps({"title": "Batch Scaling", "view": v2}))
            elif ln.startswith("result a3 "):
                say("tool a4 read_tickets " + json.dumps({"status": "all"}))
            elif ln.startswith("result a4 "):
                say("tool a5 create_ticket " + json.dumps({"title": "Add hold-lock to record button", "details": "Prevent cutouts while walking in rain."}))
            elif ln.startswith("result a5 "):
                say("tool a6 create_ticket " + json.dumps({"title": "Second same-second ticket"}))
            elif ln.startswith("result a6 "):
                say("tool a7 read_tickets " + json.dumps({"number": 43}))
            elif ln.startswith("result a7 "):
                say("tool a8 propose_todo " + json.dumps({"title": "Buy ground turkey", "due": "2026-12-15", "notes": "2 lbs lean ground turkey from Costco"}))
            elif ln.startswith("result a8 "):
                say("tool a9 propose_todo " + json.dumps({"title": "Pick up cumin and chili powder", "notes": "Check spice rack first"}))
            elif ln.startswith("result a9 "):
                break
            elif ln == "end":
                say("ended")
                sys.exit(0)
        # Simulate late-arriving TTS sentence from round 1 before turn_seg 2 -> must stay merged ABOVE tool badges!
        say("agent right now.")
        say("hist " + json.dumps({
            "role": "assistant",
            "content": "Let me save that recipe and check your tickets right now.",
            "tool_calls": [{"id": "a5", "type": "function", "function": {"name": "create_ticket", "arguments": "{\"title\":\"Add hold-lock to record button\"}"}}],
        }))
        say("hist " + json.dumps({"role": "tool", "tool_call_id": "a5", "content": "Filed system Ticket #43."}))
        say("turn_seg 2")
        say("state speaking")
        say("agent Saved your turkey chili recipe quietly and put both visuals on screen.")
        say("hist " + json.dumps({"role": "assistant", "content": "Saved your turkey chili recipe quietly and put both visuals on screen."}))
        say("state listening")
        time.sleep(0.1)
        say("saved 1 12")
    elif has_hist:
        say("you Welcome back check")
        say("state speaking")
        say("agent Resumed right where we left off.")
        say("state listening")
    else:
        # Fresh session after `+` Start fresh: stay quietly listening!
        pass

for ln in sys.stdin:
    ln = ln.strip()
    with open(log_p, "a") as lf:
        lf.write("IN " + ln + "\n")
    if ln == "retry":
        say("saved 0 0")
    elif ln == "talk":
        say("state hearing")
    elif ln == "cut":
        say("cut")
        say("state listening")
    elif ln == "pause":
        say("unheard")
        say("state listening")
    elif ln == "reset" or ln.startswith("reset "):
        say("state listening")
    elif ln == "end":
        say("ended")
        break
''')

butler_sh = os.path.join(tmp, "butler.sh")
with open(butler_sh, "w") as f:
    f.write(f'#!/bin/sh\nexec python3 -I "{butler_py}" "{butler_log}" "$@"\n')
os.chmod(butler_sh, 0o755)

env = {
    "CYBERSLATE_HEADSET": "60 100 1 6",
    "CYBERSLATE_CALL_CMD": butler_sh,
    "CYBERSLATE_READER_STUDIO": "1",
    "CYBERSLATE_WIFI_IF": "lo0",
    "CYBERSLATE_SECRETS": sec,
}

def wait_for(pred, timeout=8.0, step=0.15):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if pred():
            return True
        time.sleep(step)
    return bool(pred())

s = drive.Slate("chat", host=host, env=env, seed=seed)
try:
    wait_for(lambda: s.logged("open assistant_home"), 6.0)
    check("Home opens on assistant_home", s.logged("open assistant_home"))

    # 3A: Blank Slate from the page: the same screen, a call at once (a headset is on), none of the Assistant's tools
    s.tap(200, 330, 0.5)
    wait_for(lambda: s.logged("open blankslate") and os.path.exists(butler_log), 10.0)
    time.sleep(1.0)
    check("Blank Slate jumps straight into a call", s.logged("open blankslate") and s.logged("call: ") )
    bl = open(butler_log).read() if os.path.exists(butler_log) else ""
    check("Blank Slate's call has NO Calendar/Todo tools", "read_calendar" not in bl and "add_todo" not in bl and "write_note" not in bl, bl[:400])
    s.tap(40, 45, 1.5)   # ✕: the call ends, back on the page
    check("its ✕ ends the call and returns to the page", wait_for(lambda: s.logged("ended (") or s.logged("call: ended") or s.logged("call ended"), 6.0), s.logtext()[-400:])
    open(butler_log, "w").close()

    # 3B: Assistant: silent save badge (NO markdown popup) + multi-visual Show/Hide + saved audio card + voice card + Hold/+
    s.tap(260, 175, 0.5)
    def _asst_ready():
        hp = os.path.join(s.home, "assistant", "held.json")
        if not os.path.isfile(hp):
            return False
        try:
            hd = json.loads(open(hp).read())
            return len(hd.get("visuals", [])) == 2 and any("Ticket #43" in str(t.get("text", "")) for t in hd.get("turns", []))
        except Exception:
            return False
    wait_for(_asst_ready, 12.0)
    time.sleep(0.8)
    check("Assistant card opens Python assistant", s.logged("open assistant"))
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-live.png"))
    asst_chili = os.path.join(s.home, "assistant", "cabinet", "meals", "chili.md")
    check("Assistant created meals/chili.md in cabinet", os.path.isfile(asst_chili))
    held_d = json.loads(open(os.path.join(s.home, "assistant", "held.json")).read())
    check("Saved badge logged in transcript for silent write_note",
          any(t.get("role") == "saved" and "Turkey Chili" in t.get("text", "") for t in held_d.get("turns", [])))
    check("Visuals list stores both charts (never markdown notes)",
          len(held_d.get("visuals", [])) == 2 and held_d.get("active_vis") == 1)
    bl_tk = open(butler_log).read()
    check("read_tickets returns existing open and done tickets",
          "#41 [open]" in bl_tk and "Existing open ticket" in bl_tk and "#42 [done]" in bl_tk, bl_tk[-600:])
    check("create_ticket files #43 and #44 without same-second collision",
          "Filed system Ticket #43" in bl_tk and "Filed system Ticket #44" in bl_tk, bl_tk[-600:])
    check("read_tickets(number=43) returns full created ticket body",
          "Prevent cutouts while walking in rain." in bl_tk and "from assistant" in bl_tk, bl_tk[-600:])
    vdir = os.path.join(s.home, "vibecode")
    tfiles = sorted(f for f in os.listdir(vdir) if f.startswith("T-") and f.endswith(".txt"))
    last_val = open(os.path.join(vdir, ".last")).read().strip()
    orig41 = open(os.path.join(vdir, "T-20261214-100000.txt")).read()
    check("Ticket files created on disk (#43, #44), .last=44, existing #41 untouched",
          len(tfiles) == 4 and last_val == "44" and "Existing open ticket" in orig41, f"{tfiles} last={last_val}")
    check("Ticket created shows quiet inline badge in transcript",
          any(t.get("role") == "saved" and "Ticket #43" in t.get("text", "") for t in held_d.get("turns", [])))
    turns_3b = held_d.get("turns", [])
    check("Read-only tools log subtle inline tool-activity pills",
          any(t.get("role") == "tool" and "Checked tickets" in str(t.get("text", "")) for t in turns_3b))
    pre_idx = next((i for i, t in enumerate(turns_3b) if t.get("role") == "assistant" and "check your tickets right now." in str(t.get("text", ""))), -1)
    first_tool_idx = next((i for i, t in enumerate(turns_3b) if t.get("role") in ("saved", "tool", "proposal")), -1)
    post_idx = next((i for i, t in enumerate(turns_3b) if t.get("role") == "assistant" and "put both visuals on screen" in str(t.get("text", ""))), -1)
    check("Late pre-tool sentence merges above tool badges; post-tool reply starts new after_tool block",
          0 <= pre_idx < first_tool_idx < post_idx and bool(turns_3b[post_idx].get("after_tool")),
          f"pre={pre_idx} tool={first_tool_idx} post={post_idx}")
    prop_turns = [t for t in turns_3b if t.get("role") == "proposal" and t.get("state") == "pending"]
    check("Multiple concurrent proposals appear inline with full details",
          len(prop_turns) == 2
          and "2 lbs lean ground turkey from Costco" in str(prop_turns[0].get("prop", {}).get("details", ""))
          and "Check spice rack first" in str(prop_turns[1].get("prop", {}).get("details", "")),
          f"props={len(prop_turns)}")

    # Tap Hide on Assistant Desk (y = HEADER_H(74)+10 = 84; bar_h=46 -> cy=90..124, cx=634..708)
    s.tap(670, 108, 0.8)
    bl_asst = open(butler_log).read()
    check("Assistant Hide notifies call helper via `context` (Ticket #264)",
          'IN context User dismissed the visual "Batch Scaling"' in bl_asst)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-hidden-saved.png"))

    # Tap "2 visuals hidden · Show" bar (x=140, y=106) -> brings visual back!
    s.tap(140, 106, 0.8)
    bl_asst2 = open(butler_log).read()
    check("Assistant Show bar restores visual & sends `context`",
          'IN context User opened the visual "Batch Scaling"' in bl_asst2)

    # Tap Audio saved offline card (right above footer: footer_top = 836, card = 756..830)
    s.tap(300, 792, 0.8)
    bl_retry = open(butler_log).read()
    check("Tapping Audio saved card sends `retry` to call helper", "IN retry" in bl_retry)

    # Hide Visual Desk again so the full scrollable transcript shows both inline proposals & ticket pills
    s.tap(670, 108, 0.8)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-inline-proposals.png"))

    # Tap Approve on inline proposal #1 ("Buy ground turkey") & Dismiss on inline proposal #2 ("Pick up cumin")
    # Bottom-up in tx (bot ~826): assistant after_tool (~84px) -> prop #2 (~206px, y~536..742, btns y~692) -> prop #1 (~232px, y~304..536, btns y~486)
    s.tap(540, 482, 1.0)
    cal_inbox = os.path.join(s.home, "calendar", "inbox")
    inbox_files = sorted(os.listdir(cal_inbox)) if os.path.isdir(cal_inbox) else []
    check("Tapping inline Approve hands todo_add to Calendar inbox",
          len(inbox_files) > 0 and "Buy ground turkey" in open(os.path.join(cal_inbox, inbox_files[0])).read(),
          f"inbox={inbox_files}")

    # Now proposal #1 collapsed to a 46px approved pill, so proposal #2 sits cleanly near bottom; tap Dismiss (left button)
    s.tap(200, 690, 0.8)
    held_after_prop = json.loads(open(os.path.join(s.home, "assistant", "held.json")).read())
    p_states = [t.get("state") for t in held_after_prop.get("turns", []) if t.get("role") == "proposal"]
    check("Second inline proposal can be dismissed independently",
          p_states == ["approved", "dismissed"], f"states={p_states}")

    # Tap the approved `✓ Added to-do · Buy ground turkey ›` pill -> opens detail modal -> tap Undo (`Remove to-do`)!
    # In the rendered transcript, the approved pill sits at y ~ 634..670 (above the Dismissed row at y ~ 678)
    s.tap(220, 650, 0.9)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-detail-modal.png"))
    # Modal Undo button sits on right half of centered modal (~x=520, y~588); wait 2.2s so the 1.6s toast closes cleanly
    s.tap(520, 588, 2.2)
    inbox_after_undo = sorted(os.listdir(cal_inbox)) if os.path.isdir(cal_inbox) else []
    undo_bodies = [open(os.path.join(cal_inbox, fn)).read() for fn in inbox_after_undo]
    held_after_undo = json.loads(open(os.path.join(s.home, "assistant", "held.json")).read())
    reverted_ok = any(t.get("role") == "proposal" and (t.get("meta") or {}).get("reverted") for t in held_after_undo.get("turns", []))
    check("Tapping approved pill opens detail modal and Undo reverts to-do in Calendar inbox",
          reverted_ok and any('"todo_delete"' in b and "Buy ground turkey" in b for b in undo_bodies),
          f"reverted={reverted_ok} inbox={inbox_after_undo}")

    # Tap header Voice/Speed button (x = 286..390, y = 37) -> opens kit.voice_card
    s.tap(340, 37, 0.8)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-voice-card.png"))
    # Tap `+` inside voice_card to bump reading speed live -> sends `speed` to call helper!
    s.tap(430, 160, 0.6)
    bl_sp = open(butler_log).read()
    check("Header voice/speed card changes call speed live", "IN speed " in bl_sp, bl_sp[-200:])
    # Tap `Voice ›` row inside voice_card (y = HEADER_H + 4 + 150..214 = 228..292) -> opens Studio voice picker!
    s.tap(340, 260, 0.8)
    check("Voice row opens voice-pick during active call", s.logged("open voice-pick"))
    # Tap a Studio voice cell (first American/British cell at y ~ 284, x ~ 115) -> sends `voice` + `sample` to call helper!
    s.tap(115, 284, 0.8)
    bl_vc = open(butler_log).read()
    check("Picking voice in-call switches live call voice & plays SCO sample",
          "IN voice " in bl_vc and "IN sample Hello!" in bl_vc, bl_vc[-300:])
    # Close voice-pick (`‹` Back top-left x=44, y=37), then close voice_card by tapping below it
    s.tap(44, 37, 0.8)
    s.tap(600, 500, 0.6)

    # Tap standard ‹ Back (x=44, y=37) -> silently holds session (NO popup!)
    s.tap(44, 37, 1.5)
    st_p = os.path.join(s.home, "assistant", "status.txt")
    st_txt = open(st_p).read().strip() if os.path.isfile(st_p) else ""
    check("Standard Back holds session silently and updates Home card",
          st_txt.startswith("Holding:") and os.path.isfile(os.path.join(s.home, "assistant", "held.json")), st_txt)

    # Re-open Assistant -> resumes WITH --history carrying exact structured tool_calls + tool results
    s.tap(260, 175, 2.5)
    bl_res = open(butler_log).read()
    check("Resuming held Assistant passes exact structured --history with tool_calls and tool results",
          "--history" in bl_res and "HIST " in bl_res and '"tool_calls"' in bl_res and '"role": "tool"' in bl_res,
          bl_res[-400:])

    # Capacitive touch micro-dropout debounce test on Push to talk:
    # A 60 ms EV_UP->EV_DOWN flicker must NOT pause capture; a real lift (>180 ms) MUST send pause.
    pauses_0 = open(butler_log).read().count("IN pause")
    talks_0 = open(butler_log).read().count("IN talk")
    s._touch("down", 230, 950); time.sleep(0.20)
    s._touch("up", 230, 950); time.sleep(0.06)
    s._touch("down", 231, 950); time.sleep(0.28)
    bl_flicker = open(butler_log).read()
    check("PTT absorbs 60 ms capacitive touch micro-dropout without pausing",
          bl_flicker.count("IN talk") > talks_0 and bl_flicker.count("IN pause") == pauses_0,
          f"talks={talks_0}->{bl_flicker.count('IN talk')} pauses={pauses_0}->{bl_flicker.count('IN pause')}")
    s._touch("up", 231, 950); time.sleep(0.35)
    bl_rel = open(butler_log).read()
    check("PTT real lift (>180 ms) sends pause cleanly",
          bl_rel.count("IN pause") == pauses_0 + 1,
          f"pauses={pauses_0}->{bl_rel.count('IN pause')}")

    # Tap `+` in header (right of title, left of status pill: x ~ 530, y = 37) -> opens Confirm card!
    calls_before_reset = open(butler_log).read().count("CALL ")
    s.tap(530, 37, 0.9)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-fresh-confirm.png"))
    # Confirm card sits in lower half (tap y=37 < DH/2 -> card at y=560; buttons at y=560+174..240 = 734..800, Yes on right x~530)
    s.tap(530, 770, 1.5)
    sdir = os.path.join(s.home, "assistant", "sessions")
    arch_json = sorted(f for f in os.listdir(sdir) if f.endswith(".json")) if os.path.isdir(sdir) else []
    arch_md = sorted(f for f in os.listdir(sdir) if f.endswith(".md")) if os.path.isdir(sdir) else []
    arch_body = open(os.path.join(sdir, arch_md[0]), encoding="utf-8").read() if arch_md else ""
    bl_reset = open(butler_log).read()
    check("Confirming `+` Start fresh archives prior session to sessions/{json,md} before clearing held.json",
          not os.path.exists(st_p) and not os.path.exists(os.path.join(s.home, "assistant", "held.json"))
          and len(arch_json) == 1 and len(arch_md) == 1 and "turkey chili" in arch_body.lower()
          and "Checked tickets" in arch_body,
          f"json={arch_json} md={arch_md}")
    check("Confirming `+` Start fresh resets active call over warm SCO without re-spawning helper",
          bl_reset.count("CALL ") == calls_before_reset and "IN reset" in bl_reset,
          f"calls={calls_before_reset}->{bl_reset.count('CALL ')}")
    # Test Assistant VoiceDock: toggle Continuous On -> sends `continuous 1`, Send stays dimmed until words appear -> Power stops
    sends_before_c = open(butler_log).read().count("IN send")
    s.tap(130, 861, 0.8)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-continuous-idle.png"))
    s.tap(650, 950, 0.6)
    bl_cont = open(butler_log).read()
    check("Continuous On notifies call helper (`continuous 1`) and keeps Send disabled until words are transcribed",
          "IN continuous 1" in bl_cont and bl_cont.count("IN send") == sends_before_c,
          f"sends={sends_before_c}->{bl_cont.count('IN send')}")
    # The voice card open over the dock (header button x = 286..390, y = 37): Power still stops the microphone
    s.tap(338, 37, 0.8)
    offs_before = open(butler_log).read().count("IN continuous 0")   # (each call's start says it once too)
    s._line("powerkey 1 0 0 0"); time.sleep(0.8)
    bl_cont_off = open(butler_log).read()
    check("Assistant VoiceDock: Power button in Continuous stops capture (`continuous 0`) without opening Shortcuts, a card open over the dock or not",
          s.logged("power button: active capture stopped") and not s.logged("power button: the menu")
          and bl_cont_off.count("IN continuous 0") == offs_before + 1,
          f"offs={offs_before}->{bl_cont_off.count('IN continuous 0')}")
    s.tap(380, 600, 0.6)              # (below the card: closed)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-no-words-bubble.png"))
    # Ephemeral `(no words heard)` bubble must NOT enable Send and must NOT persist into held.json on Back!
    s.tap(650, 950, 0.5)
    check("Placeholder `(no words heard)` bubble keeps Send disabled", open(butler_log).read().count("IN send") == sends_before_c)

    # Interrupt dock button in BOTH PTT mode (sends `cut`, stays Paused) and Continuous mode (sends `talk`, resumes hearing)
    ctrl_p = butler_log + ".ctrl"
    with open(ctrl_p, "a") as cf:
        cf.write("state speaking\n")
    time.sleep(0.5)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-interrupt-ptt.png"))
    cuts_0 = open(butler_log).read().count("IN cut")
    talks_0 = open(butler_log).read().count("IN talk")
    s.tap(260, 950, 0.8)   # Tap Interrupt button in PTT mode
    bl_ic = open(butler_log).read()
    check("VoiceDock Interrupt button in PTT mode sends `cut` (not `talk`) and does not latch PTT hold",
          bl_ic.count("IN cut") == cuts_0 + 1 and bl_ic.count("IN talk") == talks_0,
          f"cuts={cuts_0}->{bl_ic.count('IN cut')} talks={talks_0}->{bl_ic.count('IN talk')}")
    # Switch to Continuous On and inject speaking state again
    s.tap(130, 861, 0.7)
    with open(ctrl_p, "a") as cf:
        cf.write("state speaking\n")
    time.sleep(0.5)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-interrupt-continuous.png"))
    cuts_1 = open(butler_log).read().count("IN cut")
    talks_1 = open(butler_log).read().count("IN talk")
    s.tap(260, 950, 0.8)   # Tap Interrupt button in Continuous mode
    bl_ic2 = open(butler_log).read()
    check("VoiceDock Interrupt button in Continuous mode sends `talk` (cuts reply and starts listening)",
          bl_ic2.count("IN talk") == talks_1 + 1 and bl_ic2.count("IN cut") == cuts_1,
          f"talks={talks_1}->{bl_ic2.count('IN talk')} cuts={cuts_1}->{bl_ic2.count('IN cut')}")
    # Turn Continuous back off; Back to Home -> empty chat with only `(no words heard)` leaves ZERO held.json / status.txt behind
    s.tap(130, 861, 0.7)
    s.tap(44, 37, 1.2)
    check("Leaving empty chat after `(no words heard)` persists no held.json or status.txt",
          not os.path.exists(os.path.join(s.home, "assistant", "held.json"))
          and not os.path.exists(os.path.join(s.home, "assistant", "status.txt")))

    # 3C: Files › does NOT start a ghost voice call, and its Sessions tab opens the archived conversation read-only!
    calls_before = open(butler_log).read().count("CALL ")
    s.tap(650, 175, 1.8)
    calls_after = open(butler_log).read().count("CALL ")
    check("Opening Files › starts ZERO ghost voice calls", calls_after == calls_before, f"{calls_before} -> {calls_after}")
    # Tap Sessions tab (HEADER_H=88; Notes is x~30..130, Sessions is x~164..320, y~116)
    s.tap(210, 116, 0.9)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-files-sessions.png"))
    # Tap first archived session row (y = HEADER_H+56+8 = 152..256)
    s.tap(300, 200, 0.9)
    if shot_dir:
        s.shot(os.path.join(shot_dir, "assistant-session-doc.png"))
    check("Tapping archived session in Files › Sessions opens read-only DocScreen without crash", not s.logged("CRASH"))
    s.tap(44, 37, 0.8)   # Back from DocScreen to FilesScreen
    s.tap(44, 37, 1.0)   # Back from FilesScreen to Home
finally:
    s.close()

# 3C2: Migration 011 rescues orphaned .jobs/call-hist.jsonl idempotently
print("\n[3.5] Migration 011-assistant-sessions.sh")
mig_tmp = tempfile.mkdtemp(prefix="mig11-test-")
try:
    jdir = os.path.join(mig_tmp, "assistant", ".jobs")
    os.makedirs(jdir)
    with open(os.path.join(jdir, "call-hist.jsonl"), "w", encoding="utf-8") as f:
        f.write(json.dumps({"role": "user", "content": "Review my training ideas from the walk"}) + "\n")
        f.write(json.dumps({"role": "assistant", "content": "Let's walk through each idea."}) + "\n")
    menv = dict(os.environ, CYBERSLATE_HOME=mig_tmp, CYBERSLATE_ROOT=ROOT)
    r1 = subprocess.run(["sh", os.path.join(ROOT, "device", "migrations", "011-assistant-sessions.sh")], env=menv, capture_output=True, text=True)
    r2 = subprocess.run(["sh", os.path.join(ROOT, "device", "migrations", "011-assistant-sessions.sh")], env=menv, capture_output=True, text=True)
    msdir = os.path.join(mig_tmp, "assistant", "sessions")
    mfiles = sorted(os.listdir(msdir)) if os.path.isdir(msdir) else []
    check("011-assistant-sessions.sh rescues call-hist.jsonl idempotently into sessions/{json,md}",
          r1.returncode == 0 and r2.returncode == 0 and len(mfiles) == 2 and "already rescued" in r2.stdout,
          f"r1={r1.stdout.strip()} r2={r2.stdout.strip()} files={mfiles}")
finally:
    shutil.rmtree(mig_tmp, ignore_errors=True)

# 3C3: Journal -> Assistant Turn-1 handoff (ephemeral: no Journal save/brief, no source badge; works with Continuous On)
print("\n[3.6] Journal -> Assistant Turn-1 handoff (ephemeral + Continuous: On + overlay Back)")
jmic = os.path.join(tmp, "jmic.sh")
jmic_log = os.path.join(tmp, "jmic.log")
with open(jmic, "w") as f:
    f.write(f'''#!/bin/sh
[ "$1" = record ] || exit 2
sleep 0.2; echo rec; echo stream_on
echo "partial Thinking through our firehouse chili prep"
sleep 0.2
echo "final 0 1800 Thinking through our firehouse chili prep for five people."
while read l; do
    case "$l" in
        pause) echo paused ;;
        resume) echo resumed ;;
        stop|sent) echo "END $l" >> "{jmic_log}"; break ;;
    esac
done
python3 -I -c "
import os, struct, sys
n = 32000
for o in sys.argv[1:]:
    f = os.fdopen(int(o[1:]), 'wb') if o[:1] == '@' else open(o, 'wb')
    f.write(b'RIFF' + struct.pack('<I', 36 + 2 * n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 16000, 32000, 2, 16) + b'data' + struct.pack('<I', 2 * n) + bytes(2 * n))" "$2" $4
echo "done 2.0"
''')
os.chmod(jmic, 0o755)
branch_seed = os.path.join(tmp, "branch_seed")
shutil.copytree(seed, branch_seed)
os.makedirs(os.path.join(branch_seed, "assistant"), exist_ok=True)
open(os.path.join(branch_seed, "assistant", ".pyapp"), "w").close()
with open(os.path.join(branch_seed, "assistant", "voice-dock.conf"), "w", encoding="utf-8") as f:
    f.write("continuous=1\n")
with open(os.path.join(branch_seed, "assistant", "held.json"), "w", encoding="utf-8") as f:
    json.dump({"topic": "Earlier held chat", "started": time.time() - 300, "updated": time.time() - 60,
               "turns": [{"role": "user", "text": "Earlier held chat question"}, {"role": "assistant", "text": "Earlier reply."}]}, f)
os.makedirs(os.path.join(branch_seed, "journal"), exist_ok=True)
open(os.path.join(branch_seed, "journal", ".pyapp"), "w").close()
with open(os.path.join(branch_seed, "journal", "settings.conf"), "w") as f:
    f.write("brief=1\nauto=1\n")
with open(os.path.join(branch_seed, "journal", "last"), "w") as f:
    f.write("5\n")
with open(os.path.join(branch_seed, "journal", "journal.jsonl"), "w") as f:
    f.write(json.dumps({"n": 5, "date": "2026-12-16", "time": "09:00", "text": "Existing entry."}) + "\n")
branch_log = os.path.join(tmp, "branch_butler.log")
branch_sh = os.path.join(tmp, "branch_butler.sh")
with open(branch_sh, "w") as f:
    f.write(f'''#!/bin/sh
echo "CALL $*" >> "{branch_log}"
echo "state listening"
answered=0
while read l; do
    echo "IN $l" >> "{branch_log}"
    case "$l" in
        first\\ *)
            echo "you ${{l#first }}"
            echo "state thinking"
            sleep 0.25
            echo "state speaking"
            echo "agent Got your firehouse chili prep note."
            answered=1
            echo "ANSWERED" >> "{branch_log}"
            echo "state listening"
            ;;
        talk)
            if [ "$answered" = 0 ]; then
                echo "PREMATURE_TALK" >> "{branch_log}"
            fi
            echo "state hearing"
            ;;
        end) break ;;
    esac
done
echo ended
''')
os.chmod(branch_sh, 0o755)
s_br = drive.Slate("journal", host=host, seed=branch_seed, env={
    "CYBERSLATE_HEADSET": "60 100 1 6",
    "CYBERSLATE_MIC_CMD": jmic,
    "CYBERSLATE_CALL_CMD": branch_sh,
    "CYBERSLATE_WIFI_IF": "lo0",
    "CYBERSLATE_SECRETS": sec,
})
try:
    wait_for(lambda: s_br.logged("open journal"), 6.0)
    # Headset button opens full-screen NotebookScreen in State C (Continuous On) -> live partial & final arrive!
    s_br._line("headset 2")
    wait_for(lambda: s_br.logged("open journal_voice"), 8.0)
    time.sleep(1.0)
    # 2nd headset press pauses into State A (Send to Assistant now enabled!)
    s_br._line("headset 2")
    time.sleep(0.8)
    # Tap Send to Assistant (State A right button: x=619, y=950)
    s_br.tap(619, 950, 0.5)
    wait_for(lambda: os.path.isfile(branch_log) and "ANSWERED" in open(branch_log).read(), 10.0)
    wait_for(lambda: os.path.isfile(branch_log) and "IN talk" in open(branch_log).read(), 5.0)
    time.sleep(0.4)
    bs_dir = os.path.join(s_br.home, "assistant", "sessions")
    bs_files = sorted(f for f in os.listdir(bs_dir) if f.endswith(".json")) if os.path.isdir(bs_dir) else []
    b_held_p = os.path.join(s_br.home, "assistant", "held.json")
    b_held = json.loads(open(b_held_p, encoding="utf-8").read()) if os.path.isfile(b_held_p) else {}
    b_bl = open(branch_log).read() if os.path.isfile(branch_log) else ""
    b_jlines = [json.loads(ln) for ln in open(os.path.join(s_br.home, "journal", "journal.jsonl")) if ln.strip()]
    b_jlast = open(os.path.join(s_br.home, "journal", "last")).read().strip()
    b_jaudio = os.listdir(os.path.join(s_br.home, "journal", "audio")) if os.path.isdir(os.path.join(s_br.home, "journal", "audio")) else []
    check("Send to Assistant archives prior held Assistant chat before seeding Turn 1",
          len(bs_files) == 1 and "Earlier held chat question" in open(os.path.join(bs_dir, bs_files[0])).read(),
          f"archived={bs_files}")
    check("Send to Assistant with Continuous: On answers Turn 1 without premature cut-in talk, then resumes listening",
          s_br.logged("open assistant")
          and "IN first Thinking through our firehouse chili prep" in b_bl
          and "PREMATURE_TALK" not in b_bl
          and b_bl.find("ANSWERED") < b_bl.find("IN talk")
          and any("Got your firehouse chili prep note." in str(t.get("text", "")) for t in b_held.get("turns", [])),
          f"log={b_bl[-400:]}")
    check("Send to Assistant skips Journal save, synopsis, WAV retention, number increment, and Journal source tag",
          len(b_jlines) == 1 and b_jlines[0].get("n") == 5
          and b_jlast == "5" and not b_jaudio
          and not s_br.logged("the agent's brief")
          and b_held.get("source") is None,
          f"jlines={len(b_jlines)} last={b_jlast} audio={b_jaudio} src={b_held.get('source')}")
    check("Send to Assistant ends the recorder with `sent` (the sent chime, no end beeps), not `stop`",
          os.path.isfile(jmic_log) and open(jmic_log).read().split("\n")[0] == "END sent",
          open(jmic_log).read() if os.path.isfile(jmic_log) else "no log")
    # Back from Assistant returns cleanly to Journal's List underneath!
    s_br.tap(44, 37, 1.5)
    check("Back from Assistant returns cleanly to Journal List without crash",
          not s_br.logged("CRASH") and s_br.logged("journal: sent to Assistant"))
finally:
    s_br.close()

# Headset overlay over another app (Pink Noise) -> Send to Assistant -> Back returns to Pink Noise (not Journal)
ov_log = os.path.join(tmp, "ov_butler.log")
ov_sh = os.path.join(tmp, "ov_butler.sh")
with open(ov_sh, "w") as f:
    f.write(open(branch_sh).read().replace(branch_log, ov_log))
os.chmod(ov_sh, 0o755)
s_ov = drive.Slate("pinknoise", host=host, seed=branch_seed, env={
    "CYBERSLATE_HEADSET": "60 100 1 6",
    "CYBERSLATE_MIC_CMD": jmic,
    "CYBERSLATE_CALL_CMD": ov_sh,
    "CYBERSLATE_WIFI_IF": "lo0",
    "CYBERSLATE_SECRETS": sec,
})
try:
    wait_for(lambda: s_ov.logged("open pinknoise"), 6.0)
    s_ov._line("headset 2")
    wait_for(lambda: s_ov.logged("open journal_voice"), 8.0)
    time.sleep(1.0)
    s_ov._line("headset 2")
    time.sleep(0.8)
    s_ov.tap(619, 950, 0.5)
    wait_for(lambda: os.path.isfile(ov_log) and "ANSWERED" in open(ov_log).read(), 10.0)
    wait_for(lambda: s_ov.logged("pyapp journal: ended"), 5.0)
    # Back from Assistant returns straight to Pink Noise without re-opening Journal!
    s_ov.tap(44, 37, 1.5)
    ov_jlines = [json.loads(ln) for ln in open(os.path.join(s_ov.home, "journal", "journal.jsonl")) if ln.strip()]
    ov_jlast = open(os.path.join(s_ov.home, "journal", "last")).read().strip()
    ov_jaudio = os.listdir(os.path.join(s_ov.home, "journal", "audio")) if os.path.isdir(os.path.join(s_ov.home, "journal", "audio")) else []
    check("Overlay headset Send to Assistant closes Journal cleanly and Back returns to underlying app",
          s_ov.logged("pyapp journal: ended") and s_ov.logged("call: ended (Assistant)")
          and len(ov_jlines) == 1 and ov_jlast == "5" and not ov_jaudio
          and "PREMATURE_TALK" not in open(ov_log).read()
          and not s_ov.logged("CRASH"),
          f"jlines={len(ov_jlines)} last={ov_jlast} audio={ov_jaudio}")
finally:
    s_ov.close()

# 3C4: Durable offline audio bubbles (Assistant + Blank Slate), auto-sync on Wi-Fi reconnect, and Home inbox filters
print("\n[3.7] Durable offline audio bubbles, system auto-sync & Inbox filters")
stt_hits: list[int] = []
class _SttH(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        ln = int(self.headers.get("Content-Length", 0))
        self.rfile.read(ln)
        stt_hits.append(ln)
        out = b"Check NVDA price and remind me to pick up milk."
        self.send_response(200)
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)
    def log_message(self, *a):
        pass
stt_srv = http.server.HTTPServer(("127.0.0.1", 0), _SttH)
threading.Thread(target=stt_srv.serve_forever, daemon=True).start()

import struct as _struct
def _make_wav(path: str, secs: int = 1) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    n = 16000 * secs
    with open(path, "wb") as wf:
        wf.write(b"RIFF" + _struct.pack("<I", 36 + 2 * n) + b"WAVEfmt "
                 + _struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16)
                 + b"data" + _struct.pack("<I", 2 * n) + bytes(2 * n))

off_sec = os.path.join(tmp, "sec_offline")
shutil.copytree(sec, off_sec)
with open(os.path.join(off_sec, "voice.env"), "w") as f:
    f.write(f"API_KEY=fake-stt-key\nTRANSCRIBE_URL=http://127.0.0.1:{stt_srv.server_port}/v1/audio/transcriptions\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n")

# (a) Personal Assistant: saved_wav persists across closing the app, survives offline reopen, and auto-syncs on Wi-Fi!
off_call_log = os.path.join(tmp, "off_call.log")
off_call_sh = os.path.join(tmp, "off_call.sh")
with open(off_call_sh, "w") as f:
    f.write(f'''#!/bin/sh
echo "CALL $*" >> "{off_call_log}"
sdir=""
prev=""
for a in "$@"; do
    if [ "$prev" = "--save-dir" ]; then sdir="$a"; fi
    prev="$a"
done
echo "state listening"
if [ -n "$sdir" ] && [ ! -f "$sdir/.emitted" ]; then
    mkdir -p "$sdir"
    touch "$sdir/.emitted"
    python3 -I -c "import struct,sys; n=16000; open(sys.argv[1],'wb').write(b'RIFF'+struct.pack('<I',36+2*n)+b'WAVEfmt '+struct.pack('<IHHIIHH',16,1,1,16000,32000,2,16)+b'data'+struct.pack('<I',2*n)+bytes(2*n))" "$sdir/S-20261216-170500-1.wav"
    echo "saved_wav S-20261216-170500-1.wav 14"
fi
while read l; do
    echo "IN $l" >> "{off_call_log}"
    case "$l" in
        play_wav\\ *) echo "wav_done" ;;
        end) break ;;
    esac
done
echo ended
''')
os.chmod(off_call_sh, 0o755)
off_seed = os.path.join(tmp, "off_seed")
shutil.copytree(seed, off_seed)
s_off = drive.Slate("chat", host=host, seed=off_seed, env={
    "CYBERSLATE_HEADSET": "60 100 1 6",
    "CYBERSLATE_CALL_CMD": off_call_sh,
    "CYBERSLATE_SECRETS": off_sec,
    "CYBERSLATE_WIFI_IF": "lo0",
})
try:
    wait_for(lambda: s_off.logged("open assistant_home"), 6.0)

    # Now open Personal Assistant -> call helper receives --save-dir & emits saved_wav -> close Assistant!
    s_off.tap(260, 175, 0.8)
    a_held_p = os.path.join(s_off.home, "assistant", "held.json")
    wait_for(lambda: os.path.isfile(a_held_p) and "S-20261216-170500-1.wav" in open(a_held_p).read(), 8.0)
    # Close Personal Assistant BEFORE transcription finishes -> WAV and inline bubble MUST survive!
    s_off.tap(44, 37, 1.5)
    a_wav = os.path.join(s_off.home, "assistant", "audio", "S-20261216-170500-1.wav")
    a_held_after = json.loads(open(a_held_p, encoding="utf-8").read()) if os.path.isfile(a_held_p) else {}
    a_stat = open(os.path.join(s_off.home, "assistant", "status.txt"), encoding="utf-8").read() if os.path.isfile(os.path.join(s_off.home, "assistant", "status.txt")) else ""
    ocl = open(off_call_log).read() if os.path.isfile(off_call_log) else ""
    check("Personal Assistant passes --save-dir and persists inline audio bubble + WAV across closing app",
          "--save-dir " in ocl and os.path.isfile(a_wav)
          and any(t.get("pending") and t.get("audio") == "S-20261216-170500-1.wav" for t in a_held_after.get("turns", []))
          and "Pending" in a_stat and "audio saved" in a_stat,
          f"wav={os.path.isfile(a_wav)} stat={a_stat!r}")
    # Reopen Personal Assistant while online -> sync_pending_audio transcribes it in place to unsent without auto-sending!
    s_off.tap(260, 175, 0.8)
    wait_for(lambda: "Check NVDA price" in open(a_held_p, encoding="utf-8").read(), 8.0)
    a_held_synced = json.loads(open(a_held_p, encoding="utf-8").read())
    check("Personal Assistant auto-transcribes saved inline audio bubble in place (unsent, never auto-sent)",
          any(t.get("role") == "user" and "Check NVDA price" in str(t.get("text", "")) and t.get("unsent") for t in a_held_synced.get("turns", []))
          and not os.path.exists(a_wav),
          str(a_held_synced.get("turns")))
finally:
    s_off.close()
    stt_srv.shutdown()

# 3D: Offline + no-headset / headset parity across Personal Assistant and Blank Slate
print("\n[4] Offline & headset parity (Assistant + Blank Slate)")
env_no_mic = {"CYBERSLATE_WIFI_IF": "lo0", "CYBERSLATE_SECRETS": sec}
s2 = drive.Slate("assistant", host=host, env=env_no_mic, seed=seed)
try:
    check("Assistant opens cleanly in text mode with no headset", s2.logged("open assistant"))
    if shot_dir:
        s2.shot(os.path.join(shot_dir, "assistant-text-fallback.png"))
finally:
    s2.close()

# 3D2: BT stack up (mic() == 1, no HFP headset) + Wi-Fi OFF -> BOTH open in text mode; Voice button disabled; Send queues unsent!
nohs_log = os.path.join(tmp, "butler_nohs.log")
nohs_sh = os.path.join(tmp, "butler_nohs.sh")
with open(nohs_sh, "w") as f:
    f.write(f'#!/bin/sh\nexec python3 -I "{butler_py}" "{nohs_log}" "$@"\n')
os.chmod(nohs_sh, 0o755)
env_off_nohs = {
    "CYBERSLATE_WIFI_IF": "nonexistent0",
    "CYBERSLATE_HEADSET": "-1 -1 0 0",
    "CYBERSLATE_CALL_CMD": nohs_sh,
    "CYBERSLATE_SECRETS": sec,
}
s_off_nohs = drive.Slate("chat", host=host, env=env_off_nohs, seed=seed)
try:
    # Personal Assistant with mic()==1 + Wi-Fi off: text mode, zero calls, no "Calls need Wi-Fi", voice button disabled
    s_off_nohs.tap(260, 175, 2.2)
    s_off_nohs.tap(696, 962, 0.8)   # tap greyed Voice button right of Send -> ignored
    check("Offline Personal Assistant with BT stack up and no headset opens in text mode with zero calls",
          s_off_nohs.logged("open assistant") and not os.path.exists(nohs_log) and not s_off_nohs.logged("Calls need Wi-Fi"))
    s_off_nohs.tap(44, 37, 1.0)     # Back to Home
    # Blank Slate with no headset + Wi-Fi off: opens typed, greyed Voice button ignored, Send queues the message unsent
    s_off_nohs.tap(260, 330, 2.2)
    s_off_nohs.tap(696, 962, 0.8)   # tap greyed Voice button right of Send -> ignored
    check("Offline Blank Slate without headset opens text mode and keeps Voice button disabled",
          s_off_nohs.logged("open blankslate") and not os.path.exists(nohs_log) and not s_off_nohs.logged("Calls need Wi-Fi"))
    s_off_nohs.tap(276, 962, 0.8)   # focus text box (opens keyboard)
    s_off_nohs.type("Check tides later")
    time.sleep(0.4)
    s_off_nohs.tap(595, 549, 1.0)   # Send (keyboard up) -> queued offline, unsent
    cur_p = os.path.join(s_off_nohs.home, "blankslate", "held.json")
    wait_for(lambda: os.path.isfile(cur_p) and "Check tides later" in open(cur_p, encoding="utf-8").read(), 4.0)
    cur_raw = open(cur_p, encoding="utf-8").read() if os.path.isfile(cur_p) else ""
    check("Offline Blank Slate Send queues message as unsent instead of blocking",
          '"unsent": true' in cur_raw and "Check tides later" in cur_raw, cur_raw[:600])
finally:
    s_off_nohs.close()

# 3D3: Headset connected (mic() == 2) + Wi-Fi OFF -> BOTH open voice mode offline; Continuous Done saves without Send!
offhs_log = os.path.join(tmp, "butler_offhs.log")
offhs_sh = os.path.join(tmp, "butler_offhs.sh")
with open(offhs_sh, "w") as f:
    f.write(f'#!/bin/sh\nexec python3 -I "{butler_py}" "{offhs_log}" "$@"\n')
os.chmod(offhs_sh, 0o755)
env_off_hs = {
    "CYBERSLATE_WIFI_IF": "nonexistent0",
    "CYBERSLATE_HEADSET": "60 100 1 6",
    "CYBERSLATE_CALL_CMD": offhs_sh,
    "CYBERSLATE_SECRETS": sec,
}
s_off_hs = drive.Slate("chat", host=host, env=env_off_hs, seed=seed)
try:
    # Blank Slate with headset + Wi-Fi off -> starts voice call offline (no "Calls need Wi-Fi")
    s_off_hs.tap(260, 330, 2.5)
    bl_bs = open(offhs_log).read() if os.path.isfile(offhs_log) else ""
    check("Offline Blank Slate with headset opens voice call without 'Calls need Wi-Fi' refusal",
          s_off_hs.logged("open blankslate") and "CALL " in bl_bs and not s_off_hs.logged("Calls need Wi-Fi"), bl_bs[:200])
    # Toggle Continuous On -> tap Done -> sends continuous 0 + pause (NOT send) and keeps continuous=1 on disk
    s_off_hs.tap(130, 861, 0.8)
    s_off_hs.tap(650, 950, 0.8)     # Done button (offline State C)
    bl_bs2 = open(offhs_log).read()
    bconf_p = os.path.join(s_off_hs.home, "blankslate", "voice-dock.conf")
    bconf = open(bconf_p).read() if os.path.isfile(bconf_p) else ""
    check("Offline Blank Slate Continuous Done pauses without calling Send and preserves continuous=1 preference",
          "IN continuous 1" in bl_bs2 and "IN pause" in bl_bs2 and "IN send" not in bl_bs2 and "continuous=1" in bconf,
          f"conf={bconf!r} log={bl_bs2[-250:]}")
    s_off_hs.tap(44, 37, 1.5)       # ✕ -> the call ends, Home
    # Personal Assistant with headset + Wi-Fi off -> starts voice call offline, Continuous Done pauses without Send
    calls_pre = open(offhs_log).read().count("CALL ")
    s_off_hs.tap(260, 175, 2.5)
    bl_pa = open(offhs_log).read()
    check("Offline Personal Assistant with headset opens voice call without 'Calls need Wi-Fi' refusal",
          bl_pa.count("CALL ") > calls_pre and not s_off_hs.logged("Calls need Wi-Fi"),
          f"calls={calls_pre}->{bl_pa.count('CALL ')}")
    pauses_pre = bl_pa.count("IN pause")
    sends_pre = bl_pa.count("IN send")
    s_off_hs.tap(130, 861, 0.8)     # Continuous On
    s_off_hs.tap(650, 950, 0.8)     # Done button (offline State C)
    bl_pa2 = open(offhs_log).read()
    vconf_p = os.path.join(s_off_hs.home, "assistant", "voice-dock.conf")
    vconf = open(vconf_p).read() if os.path.isfile(vconf_p) else ""
    check("Offline Personal Assistant Continuous Done pauses without calling Send and preserves continuous=1 preference",
          bl_pa2.count("IN pause") > pauses_pre and bl_pa2.count("IN send") == sends_pre and "continuous=1" in vconf,
          f"pauses={pauses_pre}->{bl_pa2.count('IN pause')} sends={sends_pre}->{bl_pa2.count('IN send')} conf={vconf!r}")
finally:
    s_off_hs.close()

# 3E: Grant enforcement — without `tickets=1`, read_tickets and create_ticket are refused
print("\n[5] Ticket grant enforcement (denied without tickets=1)")
sec_denied = os.path.join(tmp, "secrets_denied")
os.makedirs(os.path.join(sec_denied, "grants"), exist_ok=True)
with open(os.path.join(sec_denied, "grants", "assistant"), "w") as f:
    f.write("keys=llm.env:API_KEY\nhost=api.abvstudio.net\nreads=calendar\nlocal=1\n")
with open(os.path.join(sec_denied, "llm.env"), "w") as f:
    f.write("API_URL=http://127.0.0.1:9/v1/chat/completions\nAPI_KEY=fake\nMODEL=default\n")
denied_log = os.path.join(tmp, "butler_denied.log")
denied_sh = os.path.join(tmp, "butler_denied.sh")
with open(denied_sh, "w") as f:
    f.write(f'#!/bin/sh\nexec python3 -I "{butler_py}" "{denied_log}" "$@"\n')
os.chmod(denied_sh, 0o755)
env_denied = {
    "CYBERSLATE_HEADSET": "60 100 1 6",
    "CYBERSLATE_CALL_CMD": denied_sh,
    "CYBERSLATE_WIFI_IF": "lo0",
    "CYBERSLATE_SECRETS": sec_denied,
}
s3 = drive.Slate("assistant", host=host, env=env_denied, seed=seed)
try:
    wait_for(lambda: os.path.isfile(denied_log) and "not permitted" in open(denied_log).read(), 10.0)
    time.sleep(0.5)
    dlog = open(denied_log).read() if os.path.isfile(denied_log) else ""
    tfiles_d = [f for f in os.listdir(os.path.join(s3.home, "vibecode")) if f.startswith("T-") and f.endswith(".txt")]
    check("Without tickets=1 grant, tickets_read and ticket_create are refused",
          "not permitted" in dlog and len(tfiles_d) == 2 and s3.logged("tickets_read refused") and s3.logged("ticket_create refused"),
          f"files={len(tfiles_d)} log={dlog[-300:]}")
finally:
    s3.close()

# 3F: Unit checks — 2-at-a-time audio sync cap, live draft preservation on call end, saved_giveup release
print("\n[6] Audio sync concurrency cap & call-end draft preservation")
import main as asst_main
unit_data = os.path.join(tmp, "unit_asst")
os.makedirs(os.path.join(unit_data, "audio"), exist_ok=True)
clips = [f"S-20261217-08000{i}-{i}.wav" for i in range(5)]
for fn in clips:
    with open(os.path.join(unit_data, "audio", fn), "wb") as f:
        f.write(b"RIFF" + b"\x00" * 40)
held_u = os.path.join(unit_data, "held.json")
with open(held_u, "w", encoding="utf-8") as f:
    json.dump({"turns": [{"role": "user", "audio": fn, "secs": 2, "text": "", "pending": True} for fn in clips]}, f)

ua = asst_main.AssistantApp.__new__(asst_main.AssistantApp)
ua.data = unit_data
ua.stack = []
ua._transcribing = set()
ua._sync_queued = set()
ua._call_clips = set()
ua.running, ua.live_sid = {}, {}
in_flight = []
max_in_flight = [0]
retried = [0]
is_calling = [False]
ua.wifi = lambda: (True, True)
ua.piggyback = lambda: False
ua.logm = lambda _s: None
ua.calling = lambda: is_calling[0]
ua.call_retry = lambda: retried.__setitem__(0, retried[0] + 1)
ua.redraw = lambda *_a: None
ua.call_play_wav_stop = lambda: None
ua.play_stop = lambda: None
def _fake_transcribe(path: str, cb) -> None:
    in_flight.append((os.path.basename(path), cb))
    if len(in_flight) > max_in_flight[0]:
        max_in_flight[0] = len(in_flight)
ua.transcribe = _fake_transcribe

ua._call_clips.add(clips[0])
done_res = []
ua.sync_pending_audio(lambda ok: done_res.append(ok))
# While clips[0] is owned by helper, only clips[1..4] sync, at most 2 at a time
check("sync_pending_audio caps concurrency at 2 and skips _call_clips",
      len(in_flight) == 2 and max_in_flight[0] == 2 and all(fn != clips[0] for fn, _ in in_flight),
      f"in_flight={[x[0] for x in in_flight]} max={max_in_flight[0]}")
# Calling sync_pending_audio again while queued must not start duplicate uploads
ua.sync_pending_audio()
check("second sync_pending_audio does not double-queue clips waiting in queue",
      len(in_flight) == 2 and max_in_flight[0] == 2,
      f"in_flight={[x[0] for x in in_flight]} max={max_in_flight[0]}")
while in_flight:
    fn, cb = in_flight.pop(0)
    cb(True, f"words for {fn}")
check("all 4 non-call clips finished via 2-at-a-time queue",
      done_res == [True] and max_in_flight[0] == 2 and not ua._transcribing and not ua._sync_queued,
      f"done={done_res} max={max_in_flight[0]}")
is_calling[0] = True
ua.sync(lambda _ok: None)
check("Wi-Fi sync wakes running call helper with call_retry when _call_clips is non-empty",
      retried[0] == 1, f"retried={retried[0]}")

# Live heard draft becomes unsent=True on call end, and saved_giveup drops clip from _call_clips
scr = asst_main.SessionScreen.__new__(asst_main.SessionScreen)
scr.a = ua
scr.turns = []
scr.llm_hist = []
scr.visuals = []
scr.active_vis = None
scr.source = None
scr.sid = ""
scr.chat_set, scr.versions, scr.editing = {}, {}, None
scr.started_at = 0.0
scr.call_state = "listening"
scr.draft_open = False
scr.pieces_out = 1
scr.send_pending = False
scr.live_partial = ""
scr.saved_cnt = 0
scr.saved_secs = 0
scr.tool_status = ""
scr.note = ""
scr.playing_audio = ""
scr.follow = True
scr._resolved_wav_text = ""
scr._seed_echo = ""
scr.mode = "voice"
class _StubDock:
    holding = False
    continuous = False
    def timer_start(self): pass
    def timer_reset(self): pass
    def timer_pause(self): pass
    def sync_capturing(self, _v): pass
scr.dock = _StubDock()
scr.cur_seg = 0
scr.tool_seg = 0
scr._pending_proposals = lambda: []
scr._on_call("saved_wav", f"{clips[0]} 3")
scr._on_call("heard", "later phrase while earlier waits")
scr._on_call("saved_giveup", clips[0])
check("saved_giveup releases clip from _call_clips while keeping bubble",
      clips[0] not in ua._call_clips and any(t.get("audio") == clips[0] for t in scr.turns),
      f"call_clips={ua._call_clips}")
scr._on_call("ended", "")
held_after_end = json.loads(open(held_u, encoding="utf-8").read())
check("live heard draft becomes unsent=True when call ends before Send",
      any(t.get("text") == "later phrase while earlier waits" and t.get("unsent") for t in held_after_end.get("turns", [])),
      str(held_after_end.get("turns")))

# Continuous barge-in UI: false-trigger resume clears partial cleanly; real barge-in cuts agent above and shows human bubble below
scr.turns = [{"role": "user", "text": "What is on my list?"}, {"role": "assistant", "text": "First, call the dentist."}]
scr.draft_open = False
scr.pieces_out = 0
scr.send_pending = False
scr.live_partial = ""
scr.dock.continuous = True
scr.call_state = "speaking"
scr.follow = False
scr._on_call("state", "hearing")
check("barge-in hearing scrolls to bottom and enables timer without flashing Send before words",
      scr.call_state == "hearing" and scr.follow and not scr._can_send_voice(),
      f"st={scr.call_state} follow={scr.follow} send={scr._can_send_voice()}")
# False trigger resumes speaking and clears any stray partial without appending ellipsis
scr.live_partial = "stray"
scr._on_call("state", "speaking")
check("barge-in false-trigger resume clears stray partial and leaves agent text intact",
      scr.call_state == "speaking" and scr.live_partial == "" and not scr.turns[-1]["text"].endswith("…"),
      f"st={scr.call_state} partial={scr.live_partial!r} last={scr.turns[-1]!r}")
# Real barge-in: agent streams above while user's live partial renders in bottom human bubble
scr._on_call("state", "hearing")
scr._on_call("cut", "")
scr._on_call("cut", "")
scr._on_call("partial", "Hold on\tactually")
scr._on_call("agent", "Second, pick up groceries.")
check("barge-in appends single ellipsis, keeps agent text above, and streams live human bubble below with Send enabled",
      scr.turns[-1]["role"] == "assistant"
      and scr.turns[-1]["text"].startswith("First, call the dentist.…")
      and not scr.turns[-1]["text"].startswith("First, call the dentist.……")
      and "Second, pick up groceries." in scr.turns[-1]["text"]
      and scr.live_partial == "Hold on\tactually"
      and scr._can_send_voice(),
      f"turns={scr.turns[-1]!r} partial={scr.live_partial!r}")

# Offline typed queueing + explicit "Send now ›" in Personal Assistant
ua.wifi = lambda: (False, False)
ua.piggyback = lambda: False
scr.mode = "text"
scr.active_turn = None
scr.turns = []
scr.conv = None
scr.ed_text = ""
scr.draft_text = ""
scr.ed_id = "asst-0"
scr._send_text("Pick up olive oil")
check("Offline Personal Assistant _send_text queues unsent turn without invoking LLM",
      len(scr.turns) == 1 and scr.turns[0].get("text") == "Pick up olive oil" and scr.turns[0].get("unsent") is True and scr.active_turn is None,
      str(scr.turns))
check("Offline Personal Assistant _send_unsent_turns stays blocked while Wi-Fi is off",
      scr._send_unsent_turns() is False and scr.turns[0].get("unsent") is True,
      str(scr.turns))
ua.wifi = lambda: (True, True)
sent_online = []
orig_send_text = scr._send_text
scr._send_text = lambda text, already_shown=False: sent_online.append((text, already_shown))
check("Online Personal Assistant _send_unsent_turns sends queued text on explicit tap",
      scr._send_unsent_turns() is True and sent_online == [("Pick up olive oil", True)] and not scr.turns[0].get("unsent"),
      f"sent={sent_online} turns={scr.turns}")
scr._send_text = orig_send_text

# A typed message sent online: a real turn on agentkit (the request kept here, answered by hand)
asked = []
ua.llm_turn = lambda req, cb: (asked.append((req, cb)), len(asked))[1]
ua.cancel = lambda _job: None
scr.build_system = lambda voice=False: "You are the test's Assistant."
scr.turns, scr.conv, scr.active_turn, scr.live_reply = [], None, None, ""
scr._recent_prop_results = ["Dismissed \"Buy limes\"."]
# (what a call left: a spoken turn with a tool round; the typed turn must go on from it)
scr.llm_hist = [{"role": "user", "content": "What did I say about chili?"},
                {"role": "assistant", "content": "", "tool_calls": [{"id": "c1", "type": "function", "function": {"name": "search_notes", "arguments": "{\"query\": \"chili\"}"}}]},
                {"role": "tool", "tool_call_id": "c1", "content": "meals/chili.md: firehouse chili for five"},
                {"role": "assistant", "content": "You planned firehouse chili for five."}]
class _Disp:
    def tools(self, voice=False): return {"search_notes": ({"description": "x", "input_schema": {"type": "object"}}, lambda inp: "nothing")}
scr.dispatcher = _Disp()
ua.stack = [scr]   # (the screen in front: its answer lands there)
try: scr._send_text("What is on my list today?"); crashed = ""
except Exception as e: crashed = "%s: %s" % (type(e).__name__, e)
last = asked[-1][0]["messages"][-1]["content"] if asked else ""
check("Online typed send starts a turn: the message goes to the model once, with the local time once",
      not crashed and len(asked) == 1 and isinstance(last, str) and "What is on my list today?" in last and last.count("(Local time:") == 1
      and scr.turns[-1] == {"role": "user", "text": "What is on my list today?"} and scr.active_turn is not None,
      crashed or f"asked={len(asked)} last={last!r} turns={scr.turns}")
sent = asked[-1][0]["messages"] if asked else []
check("…after what was said in a call: the same conversation, its tool call and result with it",
      [m["role"] for m in sent] == ["user", "assistant", "user", "assistant", "user"]
      and sent[1]["content"][0].get("type") == "tool_use" and sent[1]["content"][0].get("input") == {"query": "chili"}
      and sent[2]["content"][0].get("type") == "tool_result" and sent[2]["content"][0].get("tool_use_id") == "c1"
      and sent[3]["content"] == "You planned firehouse chili for five.", sent)
check("…and a card tapped since the last answer is told with it, once",
      isinstance(last, str) and last.startswith("(Since your last answer, on the cards you showed: Dismissed") and scr._recent_prop_results == [], last)
if asked and not crashed:
    cb = asked[-1][1]
    cb("text", "Two things: "); cb("text", "milk and eggs.")
    streamed = scr.live_reply
    cb("message", {"role": "assistant", "content": [{"type": "text", "text": "Two things: milk and eggs."}]})
    cb("done", "end_turn")
    check("…its answer streams into the live bubble and lands as the Assistant's turn",
          streamed == "Two things: milk and eggs." and scr.turns[-1] == {"role": "assistant", "text": "Two things: milk and eggs."} and scr.active_turn is None,
          f"streamed={streamed!r} turns={scr.turns[-1:]}")
    check("…the typed turn is in the one history a call resumes from",
          len(scr.llm_hist) == 6 and scr.llm_hist[4]["role"] == "user" and "What is on my list today?" in scr.llm_hist[4]["content"]
          and scr.llm_hist[5] == {"role": "assistant", "content": "Two things: milk and eggs."}, scr.llm_hist[4:])
    import prompts as _pr
    names = [t["name"] for t in _pr.tool_specs(voice=True)]
    src_d = open(os.path.join(ROOT, "pyapps", "assistant", "prompts.py")).read()
    check("every tool the model is given has its branch in the dispatcher, and the other way round",
          all(('"%s"' % n) in src_d.split("def _dispatch", 1)[1] for n in names) and len(names) == len(set(names)), names)

# ==============================================================================
# 7. Phase 2 polish: exact Undo, /files/ web viewer, Blank Slate read, Oracle, consolidation
# ==============================================================================
print("\n[7] Exact Undo, /files/ Markdown web viewer, Blank Slate read, Oracle, consolidation")
import socket
import urllib.error
import urllib.request
import calread
import consolidate
import sessionlog

# 6a. Exact Undo of todo_add never deletes an older same-titled to-do
p2_home = os.path.join(tmp, "p2home")
os.makedirs(os.path.join(p2_home, "assistant"), exist_ok=True)
os.makedirs(os.path.join(p2_home, "calendar", "inbox"), exist_ok=True)
cal_dir_p2 = os.path.join(p2_home, "calendar")
old_todo = {"title": "Buy milk", "notes": "from last week", "priority": "normal", "uid": "old-uid-1", "created": "2026-11-01"}
with open(os.path.join(cal_dir_p2, "todo.jsonl"), "w", encoding="utf-8") as f:
    f.write(json.dumps(old_todo) + "\n")

handed_items = []
class _UndoApp:
    def __init__(self, data):
        self.data = data
        self._seq = 0
    def hand(self, target, payload, **kw):
        self._seq += 1
        handed_items.append((target, dict(payload)))
        p = os.path.join(p2_home, target, "inbox", f"{self._seq:04d}.json")
        with open(p, "w", encoding="utf-8") as f:
            json.dump(payload, f)

uapp = _UndoApp(os.path.join(p2_home, "assistant"))
prop_add, err_add = calread.build_proposal(uapp, "propose_todo", {"title": "Buy milk", "notes": "organic"})
check("build_proposal creates todo_add proposal", prop_add is not None and not err_add, err_add)
calread.execute_proposal(uapp, prop_add)
added_at_val = prop_add["inbox"].get("added_at", "")
check("execute_proposal stamps added_at on todo_add", bool(added_at_val), prop_add["inbox"])
# Undo BEFORE Calendar has filed the inbox item!
ok_rev, msg_rev = calread.revert_proposal(uapp, prop_add)
check("revert_proposal emits todo_delete carrying matching added_at when unfiled",
      ok_rev and handed_items[-1][1].get("kind") == "todo_delete" and handed_items[-1][1].get("added_at") == added_at_val
      and not handed_items[-1][1].get("uid"),
      handed_items[-1])

# Run Calendar's real Store + todo.op + file_inbox in a clean subprocess (calendar has its own views.py)
def _run_cal_file_inbox(cdir):
    code = (
        "import json, os, sys\n"
        f"sys.path[:0] = [{os.path.join(ROOT, 'pyapps', 'calendar')!r}, {os.path.join(ROOT, 'py')!r}]\n"
        "import store, todo, main as cal_main\n"
        "class S(todo.TodoMixin):\n"
        "    def __init__(self, d):\n"
        "        self.data = d; self._S = store.Store(d); self.sync_at = 0.0\n"
        "    def st(self): return self._S\n"
        "    def inbox_dir(self): return os.path.join(self.data, 'inbox')\n"
        "    def inbox_items(self):\n"
        "        d = self.inbox_dir()\n"
        "        return [(os.path.join(d, n), json.load(open(os.path.join(d, n)))) for n in sorted(os.listdir(d)) if n.endswith('.json')]\n"
        "    def sync_soon(self): pass\n"
        "    def refresh(self): pass\n"
        "    def secret_info(self, _n): return {}\n"
        "    def logm(self, _s): pass\n"
        f"a = S({cdir!r})\n"
        "cal_main.file_inbox(a)\n"
        "with a.st() as st:\n"
        "    print(json.dumps(st.items))\n"
    )
    r = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, check=True)
    return json.loads(r.stdout)

items_after_unfiled = _run_cal_file_inbox(cal_dir_p2)
remaining = [(t.get("uid"), t.get("title"), t.get("notes")) for t in items_after_unfiled]
check("file_inbox deletes ONLY the newly added to-do and preserves the older same-titled to-do",
      remaining == [("old-uid-1", "Buy milk", "from last week")], remaining)

# Now test Undo AFTER Calendar has already filed the new to-do
prop_add2, _ = calread.build_proposal(uapp, "propose_todo", {"title": "Buy milk", "notes": "second batch"})
calread.execute_proposal(uapp, prop_add2)
items_filed = _run_cal_file_inbox(cal_dir_p2)
two_items = [(t.get("title"), t.get("added_at", "")) for t in items_filed]
check("filed todo_add persists added_at on the new item only",
      len(two_items) == 2 and two_items[0][1] == "" and two_items[1][1] == prop_add2["inbox"]["added_at"], two_items)
ok_rev2, _ = calread.revert_proposal(uapp, prop_add2)
items_after_filed = _run_cal_file_inbox(cal_dir_p2)
remaining2 = [(t.get("uid"), t.get("notes")) for t in items_after_filed]
check("Undo after filing removes ONLY the matched uid and leaves older Buy milk intact",
      ok_rev2 and remaining2 == [("old-uid-1", "from last week")], remaining2)

# 6b. Read-only /files/ Markdown -> HTML viewer in Web Config AND Piggyback
web_home = os.path.join(tmp, "webhome")
web_cab_dir = os.path.join(web_home, "assistant", "cabinet")
web_cab = Cabinet(web_cab_dir)
web_cab.write_file(
    "meals/chili.md",
    "# Firehouse Chili\n\n| Item | Qty |\n|---|---|\n| Beef | **2 lb** |\n\n"
    "Check [safe](https://example.com/chili) and [bad](javascript:alert(1)) and <script>alert(2)</script> `code`.\n",
    "Add chili",
)
web_cab.write_file("meals/old.md", "# Old Draft\n\nSuperseded.\n", "Add old")
_, web_arch, _ = web_cab.archive_file("meals/old.md", "cleanup")
secret_outside = os.path.join(tmp, "outside-secret.md")
with open(secret_outside, "w") as f:
    f.write("TOP_SECRET_OUTSIDE\n")
os.symlink(secret_outside, os.path.join(web_cab_dir, "escape.md"))

def _free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p

def _http_get(url):
    try:
        with urllib.request.urlopen(url, timeout=5) as r:
            return r.status, r.headers.get("Content-Type", ""), r.read().decode("utf-8", errors="replace")
    except urllib.error.HTTPError as e:
        return e.code, e.headers.get("Content-Type", ""), e.read().decode("utf-8", errors="replace")

tok_wc = "0123456789abcdef0123456789abcdef"
wc_port = _free_port()
wc_dir = os.path.join(tmp, "wcdir")
os.makedirs(wc_dir, exist_ok=True)
wc_proc = subprocess.Popen(
    [host, "web-config", str(wc_port), tok_wc],
    env=dict(os.environ, CYBERSLATE_DIR=wc_dir, CYBERSLATE_HOME=web_home, CYBERSLATE_SECRETS=os.path.join(tmp, "wcsec")),
    stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
)
try:
    rline = wc_proc.stdout.readline().strip()
    check("web-config starts cleanly", rline.startswith("ready "), rline)
    st0, _, h0 = _http_get(f"http://127.0.0.1:{wc_port}/{tok_wc}/")
    check("web-config main page links to /files/", st0 == 200 and f"/{tok_wc}/files/" in h0, st0)
    st1, _, h1 = _http_get(f"http://127.0.0.1:{wc_port}/{tok_wc}/files/")
    check("web-config /files/ lists core & area notes and hides archive + symlinks",
          st1 == 200 and "Firehouse Chili" in h1 and "me.md" in h1 and web_arch not in h1 and "escape.md" not in h1,
          (st1, h1[:300]))
    st1a, _, h1a = _http_get(f"http://127.0.0.1:{wc_port}/{tok_wc}/files/?archive=1")
    check("web-config /files/?archive=1 shows archived notes", st1a == 200 and web_arch in h1a, st1a)
    st2, ct2, h2 = _http_get(f"http://127.0.0.1:{wc_port}/{tok_wc}/files/meals/chili.md")
    check("web-config /files/meals/chili.md renders Markdown & escapes XSS/javascript links",
          st2 == 200 and "text/html" in ct2 and "<h1>Firehouse Chili</h1>" in h2 and "<table>" in h2
          and "<strong>2 lb</strong>" in h2 and 'href="https://example.com/chili"' in h2
          and "<code>code</code>" in h2
          and "<script>" not in h2 and "&lt;script&gt;" in h2 and 'href="javascript:' not in h2,
          (st2, h2[-500:]))
    st3, ct3, h3 = _http_get(f"http://127.0.0.1:{wc_port}/{tok_wc}/files/meals/chili.md?raw=1")
    check("web-config /files/...?raw=1 serves raw text/plain",
          st3 == 200 and "text/plain" in ct3 and "# Firehouse Chili" in h3, (st3, ct3))
    st4, _, _ = _http_get(f"http://127.0.0.1:{wc_port}/{tok_wc}/files/.git/HEAD")
    st5, _, _ = _http_get(f"http://127.0.0.1:{wc_port}/{tok_wc}/files/..%2foutside-secret.md")
    st6, _, _ = _http_get(f"http://127.0.0.1:{wc_port}/{tok_wc}/files/escape.md")
    check("web-config /files/ blocks .git, traversal, and symlinks with 404",
          st4 == 404 and st5 == 404 and st6 == 404, (st4, st5, st6))
finally:
    wc_proc.terminate()
    wc_proc.wait(timeout=5)

pb_port = _free_port()
pb_spool = os.path.join(tmp, "pbspool")
os.makedirs(pb_spool, exist_ok=True)
pb_proc = subprocess.Popen(
    [host, "piggyback-serve", str(pb_port), tok_wc, pb_spool],
    env=dict(os.environ, CYBERSLATE_DIR=os.path.join(ROOT, "device"), CYBERSLATE_HOME=web_home),
    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
)
try:
    prline = pb_proc.stdout.readline().strip()
    check("piggyback-serve starts cleanly", prline.startswith("ready "), prline)
    # Register a browser session via /hello
    req_h = urllib.request.Request(f"http://127.0.0.1:{pb_port}/{tok_wc}/hello", data=b"sid=", method="POST")
    with urllib.request.urlopen(req_h, timeout=5) as r:
        pb_sid = json.loads(r.read().decode())["sid"]
    ask_ln = pb_proc.stdout.readline().strip()
    # Before allow: /files/ MUST return 403!
    pst_before, _, _ = _http_get(f"http://127.0.0.1:{pb_port}/{tok_wc}/files/?sid={pb_sid}")
    check("piggyback /files/ refuses unapproved browser with 403", pst_before == 403, (pst_before, ask_ln))
    # Approve this exact sid
    pb_proc.stdin.write(f"allow {pb_sid}\n")
    pb_proc.stdin.flush()
    time.sleep(0.05)
    pst_after, _, ph_after = _http_get(f"http://127.0.0.1:{pb_port}/{tok_wc}/files/?sid={pb_sid}")
    pst_note, _, ph_note = _http_get(f"http://127.0.0.1:{pb_port}/{tok_wc}/files/meals/chili.md?sid={pb_sid}")
    check("piggyback /files/ serves cabinet index & Markdown note after approval (preserving ?sid=)",
          pst_after == 200 and f"?sid={pb_sid}" in ph_after and "Firehouse Chili" in ph_after
          and pst_note == 200 and "<h1>Firehouse Chili</h1>" in ph_note,
          (pst_after, pst_note))
finally:
    pb_proc.terminate()
    pb_proc.wait(timeout=5)

# 6c. Blank Slate read-only search/read + migration 015 idempotency
bs_dir = os.path.join(p2_home, "blankslate")
os.makedirs(bs_dir, exist_ok=True)
bs_sid = sessionlog.archive_session(
    bs_dir,
    [{"role": "user", "text": "Explain how mSBC Bluetooth wideband speech works"},
     {"role": "assistant", "text": "mSBC uses 16 kHz modified subband coding over eSCO packets."}],
    started=1760000000.0,
    ended=1760000100.0,
    source={"title": "Bluetooth HFP Spec"},
)
# Remove chats.tsv so we verify read-only search NEVER writes chats.tsv into blankslate/
tsv_p = os.path.join(bs_dir, "chats.tsv")
if os.path.exists(tsv_p):
    os.unlink(tsv_p)
with open(os.path.join(bs_dir, "held.json"), "w", encoding="utf-8") as f:
    json.dump({"started": 1760000500.0, "updated": 1760000600.0,
               "turns": [{"role": "user", "text": "Compare sourdough hydration ratios"},
                         {"role": "assistant", "text": "75% hydration gives an open crumb."}]}, f)

class _P2App:
    def __init__(self, data):
        self.data = data
        self._wifi = (True, True)
        self._batt = (95, True)
        self.logs = []
        self.llm_reqs = []
    def wifi(self): return self._wifi
    def piggyback(self): return False
    def battery(self): return self._batt
    def logm(self, s): self.logs.append(s)
    def search_key(self): return False
    def llm_turn(self, req, cb):
        self.llm_reqs.append((req, cb))
        return len(self.llm_reqs)
    def cancel(self, _j): pass

p2_app = _P2App(os.path.join(p2_home, "assistant"))
p2_cab = Cabinet(os.path.join(p2_app.data, "cabinet"))
p2_cab.write_file("me.md", "# About Me\n\nSECRET_OWNER_NAME_XYZ999 lives at 742 Evergreen Terrace.\n", "Private profile")
p2_rad = radicale.RadicaleStore(p2_app)
disp = prompts.ToolDispatcher(
    app=p2_app, cabinet=p2_cab, rad=p2_rad,
    on_visual=lambda _v: None, on_saved=lambda _t, _m: None,
    on_proposal=lambda _p: None, on_tool_activity=lambda _i, _t: None,
    answer_proposals=lambda: "None",
)

bs_list = disp.run("search_blankslate_chats", {})
check("search_blankslate_chats lists held + archived chats without writing chats.tsv",
      "held" in bs_list and bs_sid in bs_list and not os.path.exists(tsv_p), (bs_list, os.path.exists(tsv_p)))
bs_q = disp.run("search_blankslate_chats", {"query": "wideband"})
check("search_blankslate_chats filters by turn text and returns snippet",
      bs_sid in bs_q and "held" not in bs_q and "wideband" in bs_q.lower(), bs_q)
bs_read = disp.run("read_blankslate_chat", {"id": bs_sid})
bs_held = disp.run("read_blankslate_chat", {"id": "held"})
check("read_blankslate_chat reads archived and held chats read-only",
      "mSBC uses 16 kHz" in bs_read and "75% hydration" in bs_held, (bs_read[:120], bs_held[:120]))

# Migration 015 idempotency
m15_sec = os.path.join(tmp, "m15sec")
os.makedirs(os.path.join(m15_sec, "grants"), exist_ok=True)
g15 = os.path.join(m15_sec, "grants", "assistant")
open(g15, "w").write("keys=llm.env:API_KEY\nhost=api.abvstudio.net\nreads=calendar\nlocal=1\ntickets=1\n")
m15_sh = os.path.join(ROOT, "device", "migrations", "015-assistant-reads-blankslate.sh")
r15a = subprocess.run(["sh", m15_sh], env=dict(os.environ, CYBERSLATE_SECRETS=m15_sec), capture_output=True, text=True)
g15_after1 = open(g15).read()
r15b = subprocess.run(["sh", m15_sh], env=dict(os.environ, CYBERSLATE_SECRETS=m15_sec), capture_output=True, text=True)
g15_after2 = open(g15).read()
check("migration 015 adds blankslate to reads= idempotently",
      r15a.returncode == 0 and r15b.returncode == 0 and "reads=calendar blankslate" in g15_after1 and g15_after1 == g15_after2,
      (g15_after1, r15a.stdout, r15b.stdout))

# 6d. ask_oracle isolation (zero private cabinet text, private=True, web_tools only, offline check)
import agentkit
p2_app._wifi = (False, False)
off_res = disp.run("ask_oracle", {"question": "What is the boiling point of water at 5000 feet?"})
check("ask_oracle refuses cleanly while offline", isinstance(off_res, str) and "offline" in off_res.lower(), off_res)

p2_app._wifi = (True, True)
p2_app.llm_reqs.clear()
ora = disp.run("ask_oracle", {"question": "What is the boiling point of water at 5000 feet?", "recency": "year"})
check("ask_oracle returns agentkit.Later when online", isinstance(ora, agentkit.Later), type(ora))
ora_out = []
if isinstance(ora, agentkit.Later):
    ora.start(lambda text, err=False: ora_out.append((text, err)))
    check("ask_oracle launches stateless local-Studio turn with ZERO private context and web_tools only",
          len(p2_app.llm_reqs) == 1
          and p2_app.llm_reqs[0][0].get("private") is True
          and p2_app.llm_reqs[0][0].get("model") == "default"
          and "SECRET_OWNER_NAME_XYZ999" not in json.dumps(p2_app.llm_reqs[0][0])
          and sorted(t["name"] for t in p2_app.llm_reqs[0][0].get("tools", [])) == ["web_fetch", "web_search"],
          p2_app.llm_reqs[0][0] if p2_app.llm_reqs else None)
    ocb = p2_app.llm_reqs[0][1]
    ocb("message", {"role": "assistant", "content": [{"type": "text", "text": "About 202.9 F (94.9 C). https://example.com/bp"}]})
    ocb("done", "end_turn")
    check("ask_oracle settles with external-reference framing and removes scratch conv",
          len(ora_out) == 1 and not ora_out[0][1]
          and ora_out[0][0].startswith("[Oracle web research")
          and "202.9 F" in ora_out[0][0]
          and not os.listdir(os.path.join(p2_app.data, ".oracle")),
          ora_out)

# 6e. Cabinet consolidation guards + tool execution
p2_app._batt = (80, False)
p2_app.llm_reqs.clear()
c_res = []
consolidate.maybe_consolidate(p2_app, p2_cab, lambda ok: c_res.append(ok))
check("maybe_consolidate skips without network call when not charging",
      c_res == [True] and len(p2_app.llm_reqs) == 0, (c_res, len(p2_app.llm_reqs)))

p2_cab.write_file("meals/dup.md", "# Chili Copy\n\nDuplicate of chili.\n", "Add duplicate")
p2_cab.write_file("me.md", "# About Me\n\n- Typical wake / sleep times: (not noted yet)\n- Actually wakes at 6:00 AM.\n", "Add wake time")
p2_app._batt = (100, True)
p2_app._wifi = (True, True)
c_done = []
consolidate.maybe_consolidate(p2_app, p2_cab, lambda ok: c_done.append(ok))
check("maybe_consolidate starts local-Studio consolidation pass when charging + online + new commits",
      len(p2_app.llm_reqs) == 1 and p2_app.llm_reqs[0][0].get("private") is True
      and sorted(t["name"] for t in p2_app.llm_reqs[0][0].get("tools", [])) == ["archive_note", "edit_note", "list_notes", "read_note"],
      p2_app.llm_reqs[0][0] if p2_app.llm_reqs else None)
if p2_app.llm_reqs:
    cb1 = p2_app.llm_reqs[0][1]
    cb1("message", {"role": "assistant", "content": [
        {"type": "tool_use", "id": "t1", "name": "edit_note", "input": {
            "path": "me.md", "old_text": "- Typical wake / sleep times: (not noted yet)\n- Actually wakes at 6:00 AM.",
            "new_text": "- Typical wake / sleep times: 6:00 AM", "summary": "remove resolved placeholder"}},
        {"type": "tool_use", "id": "t2", "name": "archive_note", "input": {
            "path": "meals/dup.md", "reason": "duplicate"}},
    ]})
    cb1("done", "tool_use")
    if len(p2_app.llm_reqs) == 2:
        cb2 = p2_app.llm_reqs[1][1]
        cb2("message", {"role": "assistant", "content": [{"type": "text", "text": "Consolidated 2 items."}]})
        cb2("done", "end_turn")
check("consolidation commits edit + archive and records state so next pass skips",
      c_done == [True] and "(not noted yet)" not in p2_cab.read_raw("me.md")
      and not os.path.exists(os.path.join(p2_cab.root, "meals/dup.md"))
      and consolidate.needs_consolidation(p2_app, p2_cab)[0] is False,
      (c_done, consolidate.needs_consolidation(p2_app, p2_cab)))

# 7f. Continuous Send resilience: `voiced 1` enables Send & headset Play even when live WS partials are down
import slate
scr.mode = "voice"
scr.call_state = "hearing"
scr.dock.continuous = True
scr.draft_open = False
scr.pieces_out = 0
scr.live_partial = ""
scr.has_voice = False
scr.saved_cnt = 0
scr.send_pending = False
scr.turns = []
ua.wifi = lambda: (True, True)
check("Continuous hearing starts with Send disabled before voiced signal or partial",
      not scr._can_send_voice(), (scr._has_live(), scr._can_send_voice()))
scr._on_call("voiced", "1")
check("`voiced 1` from cyberslate-call lights Send even with no live WebSocket partial",
      scr.has_voice is True and scr._can_send_voice() is True, (scr.has_voice, scr._can_send_voice()))
call_sends = []
orig_call_send = ua.call_send
ua.call_send = lambda: call_sends.append("send")
scr.detail_modal = None
scr.voice_card_open = False
scr.playing_audio = ""
scr.dock.event = lambda _e, enabled=True: False
scr.event(slate.Ev({"ev": "headset_press"}))
ua.call_send = orig_call_send
check("headset_press while hearing with voiced=1 dispatches call_send",
      call_sends == ["send"] and scr.send_pending is True, (call_sends, scr.send_pending))
scr._on_call("state", "thinking")
check("entering thinking clears has_voice", scr.has_voice is False, scr.has_voice)

shutil.rmtree(tmp, ignore_errors=True)
print(f"\nResult: {ok_n} passed, {fail_n} failed")
print("assistant-test: " + ("FAILED" if fail_n else "ok"))
sys.exit(1 if fail_n else 0)
