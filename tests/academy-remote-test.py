#!/usr/bin/env python3
"""tests/academy-remote-test.py — End-to-end test of Academy's ABVStudio background compiler client
(pyapps/academy/builder.py + main.py) running inside the real cyberslate-host binary against a local HTTP stub
implementing /academy/jobs, /build, /pause, /resume, /cover, /artifacts/{aid}, and DELETE:
  1. Opening Academy auto-syncs GET /academy/jobs with Bearer key (grants/academy), mirrors the active Studio
     build onto Home, pulls already-finished Lesson 1 + book cover automatically.
  2. Tapping the Studio build opens BuildScreen (showing 'Hosted on ABVStudio' + Blueprint with ✓ Lesson 1),
     tapping 'Build Lesson 2 next' sends POST /build {"units": [1]}, and tapping Refresh pulls Lesson 2.
  3. Tapping '+' -> 'Build from a Kindle book' -> picking sample.md uploads the book bytes via POST /academy/jobs,
     transitions seamlessly to BuildScreen ('Running on ABVStudio · safe to close Academy or sleep'), pauses via
     POST /pause, and deletes cleanly via the trash popup confirmation (DELETE /academy/jobs/{jid}).
Run: python3 -I tests/academy-remote-test.py [BUILD_DIR/cyberslate-host] [SHOT_DIR]."""
import http.server
import json
import os
import shutil
import sys
import tempfile
import threading
import time
import urllib.parse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KEY = "abv-test-academy-key-77"
SAMPLE_JPG = open(os.path.join(ROOT, "tools/shots-seed/storytime/covers/st01.jpg"), "rb").read()

SAMPLE_ART1 = {
    "id": "wealth-01-pin-factory",
    "unit_id": "pin-factory",
    "title": "The Pin Factory",
    "question": "How do ten ordinary workers make forty-eight thousand pins a day?",
    "series": "Reading Smith, lesson 1",
    "order": 1,
    "kind": "lesson",
    "style": "course",
    "book": "book",
    "sources": {"book": {"title": "The Wealth of Nations (1776)", "by": "Adam Smith", "short": "The Wealth of Nations", "where": "wealth-of-nations.epub"}},
    "why_it_matters": "Division of labor multiplies output far beyond adding raw effort.",
    "objectives": [{"id": "o1", "bloom": "understand", "statement": "Explain how task specialization multiplies output."}],
    "prerequisites": [],
    "parts": [
        {"id": "overview", "title": "Lesson Overview", "flow": [{"say": "Lesson 1 of Adam Smith's The Wealth of Nations. We examine how dividing one craft into distinct operations multiplies output."}]},
        {"id": "opening", "title": "Inside the Pin Factory", "flow": [{"say": "Smith opens Book I by walking straight into a small pin manufactory where ten workers divide the trade into eighteen operations."}]},
        {"id": "recap", "title": "Lesson Recap", "flow": [{"say": "To recap: dexterity, saved transition time, and specialized tools turn ten workers into a forty-eight-thousand-pin workshop."}]},
    ],
    "socrates": [{"ask": "Why does splitting pin-making multiply output?", "parts": ["opening"], "objective": "o1", "look_for": "Dexterity, less switching time, specialized machinery."}],
}

SAMPLE_ART2 = {
    "id": "wealth-02-invisible-hand",
    "unit_id": "invisible-hand",
    "title": "The Invisible Hand",
    "question": "How does self-interest coordinate strangers without a central planner?",
    "series": "Reading Smith, lesson 2",
    "order": 2,
    "kind": "lesson",
    "style": "course",
    "book": "book",
    "sources": {"book": {"title": "The Wealth of Nations (1776)", "by": "Adam Smith", "short": "The Wealth of Nations", "where": "wealth-of-nations.epub"}},
    "why_it_matters": "Market prices coordinate dispersed local knowledge better than distant decrees.",
    "objectives": [{"id": "o1", "bloom": "understand", "statement": "Explain how local incentives coordinate trade."}],
    "prerequisites": ["pin-factory"],
    "parts": [
        {"id": "overview", "title": "Lesson Overview", "flow": [{"say": "Lesson 2 of Adam Smith's The Wealth of Nations. We analyze how dispersed self-interest coordinates trade."}]},
        {"id": "opening", "title": "Local Knowledge and Gain", "flow": [{"say": "Smith turns to merchants who seek domestic security and return, promoting a public end they never planned."}]},
        {"id": "recap", "title": "Lesson Recap", "flow": [{"say": "To recap: prices and local knowledge align individual aims with broader social output."}]},
    ],
    "socrates": [{"ask": "How does self-interest serve strangers?", "parts": ["opening"], "objective": "o1", "look_for": "Mutual exchange aligns gain with supplying what others value."}],
}

SAMPLE_BOOK_MD = """# On Liberty
Author: John Stuart Mill
Year: 1859

## Chapter 1: Introductory

The subject of this Essay is not the so-called Liberty of the Will, so unfortunately opposed to the misnamed doctrine of Philosophical Necessity; but Civil, or Social Liberty: the nature and limits of the power which can be legitimately exercised by society over the individual.

The sole end for which mankind are warranted, individually or collectively, in interfering with the liberty of action of any of their number, is self-protection.
"""


def wait_for(pred, timeout=8.0):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout:
        if pred():
            return True
        time.sleep(0.08)
    return False


def main():
    host = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1] else None
    shot_dir = sys.argv[2] if len(sys.argv) > 2 else ""
    if shot_dir:
        os.makedirs(shot_dir, exist_ok=True)

    state = {
        "auth_bad": 0,
        "events": [],
        "jobs": {
            "job1111111111111": {
                "id": "job1111111111111",
                "slug": "wealth-of-nations",
                "title": "The Wealth of Nations",
                "author": "Adam Smith",
                "kind": "book",
                "mode": "understand",
                "status": "plan_ready",
                "note": "1 of 2 lessons ready · tap to build the rest",
                "error": "",
                "done_cards": 4,
                "total_cards": 4,
                "done_units": [0],
                "target_units": [0],
                "total_units": 2,
                "has_cover": True,
                "cover_ext": ".jpg",
                "artifacts": [
                    {"unit": 0, "order": 1, "id": SAMPLE_ART1["id"], "file": SAMPLE_ART1["id"] + ".json", "title": SAMPLE_ART1["title"]},
                ],
                "blueprint": {
                    "series": "Reading Smith",
                    "short": "Wealth of Nations",
                    "year": 1776,
                    "units": [
                        {"id": "pin-factory", "title": "The Pin Factory", "question": "How do ten ordinary workers make forty-eight thousand pins a day?", "covers": "Book I, Ch. 1", "objectives": [], "prerequisites": []},
                        {"id": "invisible-hand", "title": "The Invisible Hand", "question": "How does self-interest coordinate strangers without a central planner?", "covers": "Book IV, Ch. 2", "objectives": [], "prerequisites": ["pin-factory"]},
                    ],
                },
                "created": time.time() - 600,
                "updated": time.time() - 10,
            }
        },
        "artifacts": {
            SAMPLE_ART1["id"]: SAMPLE_ART1,
            SAMPLE_ART2["id"]: SAMPLE_ART2,
        },
        "uploaded_bytes": 0,
    }
    lock = threading.Lock()

    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass

        def send_json(self, code, obj):
            raw = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def check_auth(self):
            if self.headers.get("Authorization") != f"Bearer {KEY}":
                with lock:
                    state["auth_bad"] += 1
                self.send_json(401, {"error": "unauthorized"})
                return False
            return True

        def do_GET(self):
            if not self.check_auth(): return
            p = urllib.parse.urlsplit(self.path).path
            with lock:
                if p == "/academy/jobs":
                    state["events"].append("GET /jobs")
                    return self.send_json(200, {"jobs": list(state["jobs"].values())})
                parts = [x for x in p.split("/") if x]
                if len(parts) == 4 and parts[0] == "academy" and parts[1] == "jobs" and parts[3] == "cover":
                    state["events"].append(f"GET /cover:{parts[2]}")
                    self.send_response(200)
                    self.send_header("Content-Type", "image/jpeg")
                    self.send_header("Content-Length", str(len(SAMPLE_JPG)))
                    self.end_headers()
                    self.wfile.write(SAMPLE_JPG)
                    return
                if len(parts) == 5 and parts[0] == "academy" and parts[1] == "jobs" and parts[3] == "artifacts":
                    aid = parts[4]
                    art = state["artifacts"].get(aid)
                    if art:
                        state["events"].append(f"GET /art:{aid}")
                        return self.send_json(200, art)
            self.send_json(404, {"error": "not found"})

        def do_POST(self):
            if not self.check_auth(): return
            n = int(self.headers.get("Content-Length") or 0)
            body = self.rfile.read(n) if n > 0 else b""
            u = urllib.parse.urlsplit(self.path)
            p = u.path
            qs = urllib.parse.parse_qs(u.query)
            with lock:
                if p == "/academy/jobs":
                    state["uploaded_bytes"] = len(body)
                    state["upload_qs"] = {k: v[0] for k, v in qs.items()}
                    state["events"].append("POST /jobs")
                    jid = "job2222222222222"
                    j = {
                        "id": jid,
                        "slug": "on-liberty",
                        "title": (qs.get("title") or ["On Liberty"])[0],
                        "author": "John Stuart Mill",
                        "kind": "book",
                        "style": (qs.get("style") or ["course"])[0],
                        "ratio": int((qs.get("ratio") or ["0"])[0] or 0),
                        "mode": "understand",
                        "status": "cards",
                        "note": "Reading chunk 1 of 3 (ch1)…",
                        "error": "",
                        "done_cards": 0,
                        "total_cards": 3,
                        "done_units": [],
                        "target_units": [],
                        "total_units": 0,
                        "has_cover": False,
                        "cover_ext": "",
                        "artifacts": [],
                        "created": time.time(),
                        "updated": time.time(),
                    }
                    state["jobs"][jid] = j
                    return self.send_json(202, j)
                parts = [x for x in p.split("/") if x]
                if len(parts) == 4 and parts[0] == "academy" and parts[1] == "jobs":
                    jid, act = parts[2], parts[3]
                    j = state["jobs"].get(jid)
                    if not j: return self.send_json(404, {"error": "no job"})
                    if act == "build":
                        req = json.loads(body.decode("utf-8")) if body else {}
                        state["events"].append(f"POST /build:{jid}:{req}")
                        j["status"] = "done"
                        j["done_units"] = [0, 1]
                        j["target_units"] = [0, 1]
                        j["note"] = "All 2 lessons ready"
                        j["updated"] = time.time()
                        j["artifacts"].append({
                            "unit": 1, "order": 2, "id": SAMPLE_ART2["id"],
                            "file": SAMPLE_ART2["id"] + ".json", "title": SAMPLE_ART2["title"],
                        })
                        return self.send_json(200, j)
                    if act == "pause":
                        state["events"].append(f"POST /pause:{jid}")
                        j["status"] = "paused"
                        j["note"] = "Paused · tap Resume anytime"
                        j["updated"] = time.time()
                        return self.send_json(200, j)
                    if act == "resume":
                        state["events"].append(f"POST /resume:{jid}")
                        j["status"] = "cards"
                        j["note"] = "Resuming on Studio…"
                        j["updated"] = time.time()
                        return self.send_json(200, j)
            self.send_json(404, {"error": "not found"})

        def do_DELETE(self):
            if not self.check_auth(): return
            p = urllib.parse.urlsplit(self.path).path
            parts = [x for x in p.split("/") if x]
            with lock:
                if len(parts) == 3 and parts[0] == "academy" and parts[1] == "jobs":
                    jid = parts[2]
                    state["events"].append(f"DELETE /{jid}")
                    state["jobs"].pop(jid, None)
                    return self.send_json(200, {"ok": True})
            self.send_json(404, {"error": "not found"})

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base_url = "http://127.0.0.1:%d/academy" % srv.server_address[1]

    tmp = tempfile.mkdtemp(prefix="academy-remote-")
    sec = os.path.join(tmp, "sec")
    os.makedirs(os.path.join(sec, "grants"), mode=0o700)
    with open(os.path.join(sec, "voice.env"), "w") as f:
        f.write(f"API_KEY={KEY}\nACADEMY_URL={base_url}\n")
    with open(os.path.join(sec, "grants", "academy"), "w") as f:
        f.write("keys=voice.env:API_KEY\nhost=127.0.0.1\n")
    for fp in (os.path.join(sec, "voice.env"), os.path.join(sec, "grants", "academy")):
        os.chmod(fp, 0o600)

    seed_dir = os.path.join(tmp, "seed")
    shutil.copytree(os.path.join(ROOT, "tools", "shots-seed"), seed_dir)
    os.makedirs(os.path.join(seed_dir, "books"), exist_ok=True)
    os.makedirs(os.path.join(seed_dir, "documents"), exist_ok=True)
    with open(os.path.join(seed_dir, "documents", "on-liberty.md"), "w", encoding="utf-8") as f:
        f.write(SAMPLE_BOOK_MD)

    fails = []
    def check(name, cond, detail=""):
        if not cond:
            fails.append(f"{name}" + (f" ({detail})" if detail else ""))

    s = Slate("academy", seed=seed_dir, env={"CYBERSLATE_SECRETS": sec, "CYBERSLATE_BOOKS": f"{seed_dir}/books {seed_dir}/documents"}, **({"host": host} if host else {}))
    try:
        art1_path = os.path.join(s.home, "academy", "artifacts", SAMPLE_ART1["id"] + ".json")
        art2_path = os.path.join(s.home, "academy", "artifacts", SAMPLE_ART2["id"] + ".json")
        cov_path = os.path.join(s.home, "academy", "covers", "wealth-of-nations.jpg")

        # 1. Home.enter() auto-syncs GET /academy/jobs and pulls Lesson 1 + cover
        check("1a auto-pulled Lesson 1 artifact", wait_for(lambda: os.path.isfile(art1_path)), state["events"])
        check("1b auto-pulled EPUB cover", wait_for(lambda: os.path.isfile(cov_path)), state["events"])
        s.wait(0.3)
        if shot_dir:
            s.shot(os.path.join(shot_dir, "01-home-with-studio-build.png"))

        # 2. Tap The Wealth of Nations cover (slot 2 alphabetically: How to Think Out Loud, How You Learn, The Wealth of Nations)
        #    -> opens SeriesScreen with slim in-book build status strip -> tap strip -> opens BuildScreen with Blueprint!
        s.tap(190, 720)
        s.wait(0.3)
        if shot_dir:
            s.shot(os.path.join(shot_dir, "01b-series-with-build-strip.png"))
        s.tap(380, 217)
        s.wait(0.3)
        if shot_dir:
            s.shot(os.path.join(shot_dir, "02-build-plan-ready.png"))

        # 3. Tap "Build Lesson 2 next" (HOT_BUILD_ONE at y = DH - 176 + 37 = 885)
        s.tap(380, 885)
        check("2a POST /build units:[1] sent", wait_for(lambda: any("POST /build:job1111111111111" in e for e in state["events"])), state["events"])
        check("2b auto-pulled Lesson 2 artifact", wait_for(lambda: os.path.isfile(art2_path)), state["events"])
        # Let "Ready: The Invisible Hand" toast clear before navigating back
        s.wait(2.4)

        # Back to SeriesScreen, then back to Home via header ‹
        s.tap(40, 44)
        s.wait(0.3)
        s.tap(40, 44)
        s.wait(0.4)

        # 4. Tap "Build a lesson" button on Home (x=200, y=129) -> Select a book -> tap on-liberty.md (y=315)
        #    -> SizePickScreen ("Choose a size") -> tap its first card, 1/8 (a book this short is not offered in 30 minutes)
        s.tap(200, 129)
        s.wait(0.3)
        if shot_dir:
            s.shot(os.path.join(shot_dir, "02b-select-book.png"))
        s.tap(380, 315)
        s.wait(0.3)
        if shot_dir:
            s.shot(os.path.join(shot_dir, "02c-pick-size.png"))
        s.tap(380, 345)
        check("3a uploaded book via POST /jobs", wait_for(lambda: any(e.startswith("POST /jobs") for e in state["events"])), state["events"])
        check("3b uploaded full book bytes", state["uploaded_bytes"] >= len(SAMPLE_BOOK_MD) - 5, state["uploaded_bytes"])
        uq = state.get("upload_qs") or {}
        check("3c asked for lessons at 1/8, made whole", (uq.get("style"), uq.get("ratio"), uq.get("auto_build")) == ("lesson", "8", "all"), uq)
        s.wait(0.5)
        if shot_dir:
            s.shot(os.path.join(shot_dir, "03-build-running-on-studio.png"))

        # 5. Tap "Pause build" (HOT_PAUSE_RUN: left button at DH - 104 + 37 = 957, x = 220)
        s.tap(220, 957)
        check("4 POST /pause sent", wait_for(lambda: "POST /pause:job2222222222222" in state["events"]), state["events"])
        s.wait(0.3)

        # 6. Tap Trash button (right side at x = 688, y = 957) -> Confirm popup -> tap Delete (519, 502)
        s.tap(688, 957)
        s.wait(0.3)
        if shot_dir:
            s.shot(os.path.join(shot_dir, "04-confirm-delete.png"))
        s.tap(519, 502)
        check("5 DELETE /job2222222222222 sent", wait_for(lambda: "DELETE /job2222222222222" in state["events"]), state["events"])
        check("6 zero bad-auth requests", state["auth_bad"] == 0, state["auth_bad"])
    finally:
        s.close()
        srv.shutdown()
        shutil.rmtree(tmp, ignore_errors=True)

    # 7. Verify BuildManager.start_ask(): hands off to Studio on 202, falls back cleanly on 404 / no Studio!
    sys.path[:0] = [os.path.join(ROOT, "py"), os.path.join(ROOT, "pyapps", "academy")]
    import builder as bmod
    t2 = tempfile.mkdtemp(prefix="ask-fallback-")
    try:
        class _Resp:
            def __init__(self, ok, status, data=None, error=""):
                self.ok, self.status, self._d, self.error = ok, status, data, error
            def json(self): return self._d

        class _FakeApp:
            def __init__(self, mode):
                self.data = t2
                self.preview = False
                self.settings = type("S", (), {"model": "default"})()
                self.mode = mode
            def secret_env(self, fn, key):
                return "https://api.abvstudio.net/academy" if (self.mode != "no_studio" and key == "ACADEMY_URL") else ""
            def https(self, url, cb, **kw):
                if self.mode == "studio_202":
                    cb(_Resp(True, 202, {"id": "ask1234567890abc", "title": "Stoicism", "status": "researching", "note": "Researching…"}))
                elif self.mode == "studio_404":
                    cb(_Resp(False, 404, {"error": "not found"}))
                else:
                    cb(_Resp(False, 0, None, "No key configured"))
            def logm(self, _m): pass
            def redraw(self, *_a): pass
            def toast(self, *_a): pass
            def reload_arts(self): pass

        # 7a: Studio supports /jobs/ask -> returns (True, "srv-ask1234567890abc")
        res_a = []
        bm_a = bmod.BuildManager(_FakeApp("studio_202"))
        bm_a.start_ask({"title": "Stoicism", "question": "What is Stoicism?"}, lambda ok, sl: res_a.append((ok, sl)))
        check("7a start_ask -> Studio 202", res_a == [(True, "srv-ask1234567890abc")], res_a)

        # 7b: Older Studio returns 404 -> triggers transparent local fallback (False, "")
        res_b = []
        bm_b = bmod.BuildManager(_FakeApp("studio_404"))
        bm_b.start_ask({"title": "Stoicism", "question": "What is Stoicism?"}, lambda ok, sl: res_b.append((ok, sl)))
        check("7b start_ask -> 404 fallback", res_b == [(False, "")], res_b)

        # 7c: Plain LLM endpoint only (no Studio grant) -> triggers transparent local fallback & disables remote
        res_c = []
        bm_c = bmod.BuildManager(_FakeApp("no_studio"))
        bm_c.start_ask({"title": "Stoicism", "question": "What is Stoicism?"}, lambda ok, sl: res_c.append((ok, sl)))
        check("7c start_ask -> no-Studio fallback", res_c == [(False, "")] and bm_c.remote_supported is False, (res_c, bm_c.remote_supported))
    finally:
        shutil.rmtree(t2, ignore_errors=True)

    print("academy-remote-test: " + ("ok" if not fails else "FAILED: " + "; ".join(fails)))
    print("events:", state["events"])
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
