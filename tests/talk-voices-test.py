#!/usr/bin/env python3
"""
tests/talk-voices-test.py — Voice cloning inside Talk (pyapps/talk/voices_ui.py) on the Mac by real taps,
with ABVStudio's /v1/calls + /voices/mine… and a phone's LocalSend stood in for by this test:
  1. Home › Voices opens My voices, fetches GET /voices/mine with the system's key, caches voices.json,
     and syncs studio["voices"] (key never written to app data);
  2. Tapping a cloned voice opens VoiceDetailScreen:
     - Hear clone calls POST /voices/mine/{id}/audition and caches the MP3;
     - Play original calls GET /voices/mine/{id}/audio and caches the WAV;
     - Renaming via Name sends PATCH /voices/mine/{id} and updates cache + studio["voices"];
  3. Trash button opens kit.Confirm without deleting; confirming sends DELETE /voices/mine/{id}
     and removes the voice from voices.json and studio["voices"];
  4. + opens CloneVoiceScreen › From phone › Reduce background noise › Receive via LocalSend:
     sending a WAV clip from a phone fills the voice name, Save uploads raw bytes to
     POST /voices/mine?name=…&language=english&denoise=1, and the new cloned voice is cached & synced.
Usage: python3 -I tests/talk-voices-test.py [BUILD_DIR/cyberslate-host]
"""
import glob
import http.client
import http.server
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive

host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []


def check(name, cond, why=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond else "   " + str(why)[-600:]))


def wait(fn, secs=10.0):
    t = time.time()
    while time.time() - t < secs:
        if fn():
            return True
        time.sleep(0.15)
    return False


def make_wav_bytes(samples: int = 1600) -> bytes:
    """Minimal valid 16 kHz mono 16-bit PCM WAV."""
    data = b"\x00\x00" * samples
    return (
        b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVE"
        + b"fmt " + struct.pack("<IHHIIHH", 16, 1, 1, 16000, 32000, 2, 16)
        + b"data" + struct.pack("<I", len(data)) + data
    )


KEY = "k-talk-voices-1"
SAMPLE_WAV = make_wav_bytes(2400)
FAKE_MP3 = b"ID3\x03\x00\x00\x00\x00\x00\x00" + b"\xff\xfb\x90\x00" * 32

VOICES = [
    {
        "id": "v001",
        "name": "Grandpa Joe",
        "text": "Once upon a time there stood a little house.",
        "language": "english",
        "seconds": 14.2,
        "created": 1766000000.0,
        "denoised": True,
        "advice": [],
    },
]
seen = []  # (method, path, auth, body_bytes)


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def answer(self, code, body, ctype="application/json"):
        raw = b"" if body is None else (body if isinstance(body, bytes) else json.dumps(body).encode())
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def handle_one(self, method):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n) if n else b""
        auth = self.headers.get("Authorization", "")
        seen.append((method, self.path, auth, raw))
        if auth != "Bearer " + KEY:
            return self.answer(401, {"detail": "unauthorized"})
        sp = urllib.parse.urlsplit(self.path)
        p = sp.path
        qs = urllib.parse.parse_qs(sp.query)

        if method == "GET" and p == "/v1/calls":
            return self.answer(200, {
                "engines": [{"id": "haru", "label": "Haru-4B", "ready": True}],
                "groups": [{"id": "people", "label": "People"}],
                "own_voices": [{"id": "af_heart", "label": "Heart", "gender": "female", "language": "en", "note": ""}],
                "languages": [{"code": "en", "label": "English"}],
                "voices": [{"id": v["id"], "name": v["name"]} for v in VOICES],
                "characters": [],
                "presets": [{
                    "id": "haru", "label": "Haru", "hint": "A friendly chat.", "group": "people",
                    "engine": "haru", "language": "en", "kind": "chat", "speak_first": True,
                    "card": {"name": "Haru", "persona": "Friendly.", "gender": "", "backchannel": "mid",
                             "relationship": "Friend.", "situation": "A call."},
                }],
            })

        if method == "GET" and p == "/voices/mine":
            return self.answer(200, {
                "mine": list(VOICES),
                "prompts": ["Read this test passage aloud.", "Second test passage."],
                "clone_seconds": [3, 45],
                "clone_languages": ["english", "spanish", "auto"],
                "audition_text": "Hello from Qwen3-TTS!",
            })

        if method == "POST" and p == "/voices/mine":
            name = (qs.get("name") or ["Voice"])[0]
            lang = (qs.get("language") or ["english"])[0]
            denoise = (qs.get("denoise") or ["0"])[0] in ("1", "true", "yes")
            text = (qs.get("text") or ["Auto transcribed clip."])[0]
            made = {
                "id": "deadbeef0001",
                "name": name,
                "text": text,
                "language": lang,
                "seconds": 12.5,
                "created": 1766001234.0,
                "denoised": denoise,
                "advice": [],
            }
            VOICES.append(made)
            return self.answer(201, made)

        if p.startswith("/voices/mine/"):
            rest = p[len("/voices/mine/"):]
            parts = rest.split("/")
            vid = parts[0]
            v = next((x for x in VOICES if x["id"] == vid), None)
            if v is None:
                return self.answer(404, {"detail": "Voice not found"})
            if len(parts) == 1 and method == "PATCH":
                patch = json.loads(raw or b"{}")
                for k in ("name", "text", "language"):
                    if k in patch:
                        v[k] = patch[k]
                return self.answer(200, v)
            if len(parts) == 1 and method == "DELETE":
                VOICES[:] = [x for x in VOICES if x["id"] != vid]
                return self.answer(204, None)
            if len(parts) == 2 and parts[1] == "audio" and method == "GET":
                return self.answer(200, SAMPLE_WAV, "audio/wav")
            if len(parts) == 2 and parts[1] == "audition" and method == "POST":
                return self.answer(200, FAKE_MP3, "audio/mpeg")

        self.answer(404, {"detail": "not found"})

    def do_GET(self): self.handle_one("GET")
    def do_POST(self): self.handle_one("POST")
    def do_PATCH(self): self.handle_one("PATCH")
    def do_DELETE(self): self.handle_one("DELETE")


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
URL = "http://127.0.0.1:%d/v1/calls" % srv.server_address[1]

s0 = socket.socket()
s0.bind(("127.0.0.1", 0))
ls_port = s0.getsockname()[1]
s0.close()

tmp = tempfile.mkdtemp(prefix="talk-voices-")
sec = f"{tmp}/sec"
os.makedirs(f"{sec}/grants", mode=0o700)
with open(f"{sec}/voice.env", "w") as f:
    f.write("API_KEY=%s\nCALLS_LIST_URL=%s\nCALLS_URL=ws://127.0.0.1:9/v1/calls/live\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n" % (KEY, URL))
with open(f"{sec}/grants/talk", "w") as f:
    f.write("keys=voice.env:API_KEY llm.env:API_KEY llm.env:KEY\nhost=api.abvstudio.net 127.0.0.1\n")
for p in (f"{sec}/voice.env", f"{sec}/grants/talk"):
    os.chmod(p, 0o600)

ENV = {
    "CYBERSLATE_HEADSET": "60 100 1 6",
    "CYBERSLATE_WIFI_IF": "lo0",
    "CYBERSLATE_FAKE_IP": "10.0.0.5",
    "CYBERSLATE_SECRETS": sec,
    "CYBERSLATE_LOCALSEND_PORT": str(ls_port),
    "CYBERSLATE_LOCALSEND_IF": "none",
}
s = drive.Slate("talk", host=host, env=ENV, wait=3.0)


def voices_cache():
    p = f"{s.home}/talk/voices.json"
    return json.load(open(p, encoding="utf-8")) if os.path.exists(p) else {}


def contacts_studio():
    p = f"{s.home}/talk/contacts.json"
    return json.load(open(p, encoding="utf-8")).get("studio", {}) if os.path.exists(p) else {}


def reqs(method, prefix):
    return [r for r in seen if r[0] == method and r[1].startswith(prefix)]


# 1. Open Voices from Home header
s.tap(420, 44, 2.5)  # "Voices" pill in Home header
wait(lambda: bool(reqs("GET", "/voices/mine")))
check(
    "1. Home › Voices fetches GET /voices/mine with system key, caches voices.json and syncs studio.voices",
    len(reqs("GET", "/voices/mine")) >= 1
    and reqs("GET", "/voices/mine")[0][2] == "Bearer " + KEY
    and [v["id"] for v in voices_cache().get("mine", [])] == ["v001"]
    and contacts_studio().get("voices") == [{"id": "v001", "name": "Grandpa Joe"}],
    (seen, voices_cache(), contacts_studio()),
)
check(
    "1b. API key is never written into app data",
    KEY not in "".join(open(p, errors="replace").read() for p in glob.glob(f"{s.home}/talk/**", recursive=True) if os.path.isfile(p)),
)

# 2. Tap Grandpa Joe (row 0: y 96..204) -> VoiceDetailScreen
s.tap(300, 150, 2.0)

# 2a. Hear clone (Qwen3-TTS) at y 816..900
s.tap(379, 858, 2.5)
wait(lambda: bool(reqs("POST", "/voices/mine/v001/audition")))
aud_file = f"{s.home}/talk/voices-cache/audition-v001.mp3"
check(
    "2a. Hear clone calls POST /voices/mine/v001/audition and caches MP3",
    len(reqs("POST", "/voices/mine/v001/audition")) == 1
    and os.path.isfile(aud_file)
    and open(aud_file, "rb").read() == FAKE_MP3,
    (seen, os.path.exists(aud_file)),
)

# 2b. Play original recording at (300, 950)
s.tap(300, 950, 2.5)
wait(lambda: bool(reqs("GET", "/voices/mine/v001/audio")))
orig_file = f"{s.home}/talk/voices-cache/orig-v001.wav"
check(
    "2b. Play original calls GET /voices/mine/v001/audio and caches WAV",
    len(reqs("GET", "/voices/mine/v001/audio")) == 1
    and os.path.isfile(orig_file)
    and open(orig_file, "rb").read() == SAMPLE_WAV,
    (seen, os.path.exists(orig_file)),
)

# 2c. Rename voice via Name row (y 144..222)
s.tap(300, 183, 2.0)
s.type(" Sr")
s.tap(509, 44, 2.5)  # Field's Done
wait(lambda: bool(reqs("PATCH", "/voices/mine/v001")))
patches = reqs("PATCH", "/voices/mine/v001")
check(
    "2c. Renaming sends PATCH /voices/mine/v001 and updates cache & studio.voices",
    len(patches) == 1
    and json.loads(patches[0][3]) == {"name": "Grandpa Joe Sr"}
    and voices_cache()["mine"][0]["name"] == "Grandpa Joe Sr"
    and contacts_studio().get("voices") == [{"id": "v001", "name": "Grandpa Joe Sr"}],
    (patches, voices_cache(), contacts_studio()),
)

# 3. Safe delete: trash button opens Confirm without deleting; confirming sends DELETE
s.tap(684, 950, 1.5)  # Trash button
check("3a. Trash button asks first (no single-tap DELETE)", not reqs("DELETE", "/voices/mine/"))
s.tap(519, 502, 2.5)  # Confirm card's Delete
wait(lambda: bool(reqs("DELETE", "/voices/mine/v001")))
check(
    "3b. Confirming sends DELETE /voices/mine/v001 and removes voice from cache & studio.voices",
    len(reqs("DELETE", "/voices/mine/v001")) == 1
    and voices_cache().get("mine") == []
    and contacts_studio().get("voices") == [],
    (reqs("DELETE", "/voices/mine/"), voices_cache(), contacts_studio()),
)

# 4. Clone a new voice via From phone (LocalSend)
s.tap(534, 44, 2.0)   # "+" in VoicesScreen header -> CloneVoiceScreen
s.tap(550, 133, 1.5)  # "From phone" segment
sw_x = 930 if int(s.env.get("CYBERSLATE_SCREEN", "1680x1264").split("x")[0]) > 1400 else 666
s.tap(sw_x, 648, 1.0)  # Toggle "Reduce background noise" switch_pill ON

# Open LocalSend sheet
s.tap(379, 322, 2.0)  # "Receive via LocalSend"


def serving():
    out = subprocess.run(["ps", "-Ao", "args"], capture_output=True, text=True).stdout
    return any("localsend-serve" in l and str(ls_port) in l for l in out.splitlines())


def ls_req(path, body=None):
    c = http.client.HTTPConnection("127.0.0.1", ls_port, timeout=20)
    try:
        c.request("POST", "/api/localsend/v2/" + path, body=body)
        r = c.getresponse()
        return r.status, r.read()
    except OSError as exc:
        return 0, str(exc).encode()
    finally:
        c.close()


check("4a. LocalSend receiver opens for audio clip", wait(serving, 8.0), s.logtext()[-400:])

res = {}


def send_prep():
    res["r"] = ls_req("prepare-upload", json.dumps({
        "info": {"alias": "Phone", "deviceModel": "iPhone"},
        "files": {"f1": {"id": "f1", "fileName": "grandma_clip.wav", "size": len(SAMPLE_WAV), "fileType": "audio/wav"}},
    }))


th = threading.Thread(target=send_prep)
th.start()
wait(lambda: "asks to send 1 file" in s.logtext(), 8.0)
s.tap(516, 720, 1.0)  # Accept
th.join(8)
st, body = res.get("r", (0, b""))
ses = json.loads(body) if st == 200 else {}
up_st = [ls_req("upload?sessionId=%s&fileId=%s&token=%s" % (ses.get("sessionId"), k, t), SAMPLE_WAV)[0]
         for k, t in ses.get("files", {}).items()]
wait(lambda: "is in (1 file" in s.logtext(), 8.0)
s.tap(379, 773, 2.0)  # Done on LocalSend sheet
check("4b. Audio clip received via LocalSend", st == 200 and up_st == [200], (st, up_st, s.logtext()[-400:]))

# Save in CloneVoiceScreen header (voice name auto-filled as "grandma clip")
s.tap(509, 44, 3.0)
wait(lambda: bool(reqs("POST", "/voices/mine?")), 10.0)
posts = reqs("POST", "/voices/mine?")
qs = urllib.parse.parse_qs(urllib.parse.urlsplit(posts[0][1]).query) if posts else {}
check(
    "4c. Save uploads raw WAV to POST /voices/mine with name, language, denoise=1 and syncs new voice",
    len(posts) == 1
    and posts[0][2] == "Bearer " + KEY
    and posts[0][3] == SAMPLE_WAV
    and qs.get("name") == ["grandma clip"]
    and qs.get("language") == ["english"]
    and qs.get("denoise") == ["1"]
    and [v["id"] for v in voices_cache().get("mine", [])] == ["deadbeef0001"]
    and contacts_studio().get("voices") == [{"id": "deadbeef0001", "name": "grandma clip"}],
    (posts, qs, voices_cache(), contacts_studio(), s.logtext()[-600:]),
)

if not all(ok):
    print(s.logtext()[-3000:])
s.close()
shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
