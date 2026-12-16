#!/usr/bin/env python3
"""
tests/talk-test.py — Talk (cyberslate/pyapps/talk; call.c's second kind of call, slate's app.talk) on the Mac by taps,
ABVStudio's /v1/calls… and cyberslate-duplex both stood in for (the helper logs its arguments and every line it is sent;
the Studio keeps every request it got):
  Home asks the Studio who can be called with the key the system grants it (never the app's own), lists the
  person's contacts and the Studio's under its headings, and keeps the list and what the Studio said of itself;
  a row starts a call: `cyberslate-duplex call ID`, Ringing… then the model's words on the screen and in the session's
  file; Mute sends `mute 1`, again `mute 0`; Back ends the call (`end`); the helper's `note` goes to the log;
  a GPU in use at the Studio: said at the foot, no call placed; a busy line said by the helper: its sentence shown;
  the Studio not reachable: the kept list, still callable;
  a row's ⓘ: the contact's page; who answers chosen there is kept, and said to the helper (`--engine`) only then;
  Make my own from one of the Studio's, a text typed, Save: POST /v1/calls/characters (a place listed by its name,
  PersonaPlex's old text emptied); Edit and a choice: PUT; Delete: nothing at one tap, DELETE at the second;
  + New, a line typed, Write it: POST /v1/calls/characters/draft (its writer away: said, nothing made), the editor
  on what came, Save; the editor's "Have the Studio write what is empty": the contact so far sent, only what was
  empty taken; a voice chosen from those of who answers.
Usage: python3 -I tests/talk-test.py [BUILD_DIR/cyberslate-host] [SHOTS_DIR]      TALK_TEST_LOG=N: the log's last N characters
"""
import glob, http.server, json, os, shutil, sys, tempfile, threading
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive
host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
shots = sys.argv[2] if len(sys.argv) > 2 else None
ok = []
def check(n, g): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n)

KEY = "k-talk-1"
seen = []        # every request: (method, path, Authorization, the body as JSON or None)
STUDIO = {"gpu": None, "busy": None, "status": 200, "draft": 200}
BO = {"id": "0123456789ab", "label": "Uncle Bo", "hint": "Tells terrible jokes, loves fishing", "language": "en", "engine": None, "kind": "chat", "speak_first": False,
      "topic": "", "personaplex": "You enjoy having a good conversation. You are Bo.", "business": "", "business_kind": "", "voice": None, "own_voice": None, "voice_preset": None,
      "card": {"name": "Bo", "persona": "Bo is 52 and lives by a lake.", "gender": "male", "backchannel": "mid", "relationship": "Bo is the other person's uncle.", "situation": "Bo calls after fishing."}}
def preset(id, label, hint, group, engine, language="en", kind="chat", **more):
    return {"id": id, "label": label, "hint": hint, "group": group, "engine": engine, "language": language, "kind": kind, "speak_first": True,
            "card": {"name": label.split()[0], "persona": "%s is someone to call. Friendly and quick." % label, "gender": "", "backchannel": "mid",
                     "relationship": "The other person is a caller.", "situation": "A phone call."}, **more}
LISTING = {
    "engines": [{"id": "haru", "label": "Haru-4B", "ready": True}, {"id": "personaplex", "label": "PersonaPlex-7B", "ready": True, "languages": ["en"],
                                                                     "voices": [{"id": "NATF2", "label": "Natural female 3"}, {"id": "NATM1", "label": "Natural male 2"}]},
                {"id": "moshi", "label": "Moshi", "ready": True, "card": False, "languages": ["en"]}, {"id": "voicechat", "label": "VoiceChat 11B", "ready": False}],
    "groups": [{"id": "people", "label": "People"}, {"id": "places", "label": "Places to call"}, {"id": "languages", "label": "Other languages"}],
    "own_voices": [{"id": "af_heart", "label": "Heart", "gender": "female", "language": "en", "note": ""}, {"id": "am_michael", "label": "Michael", "gender": "male", "language": "en", "note": ""},
                   {"id": "bm_george", "label": "George", "gender": "male", "language": "en", "note": "British"}, {"id": "ef_dora", "label": "Dora", "gender": "female", "language": "es", "note": ""}],
    "languages": [{"code": "en", "label": "English"}, {"code": "es", "label": "Español"}, {"code": "de", "label": "Deutsch"}], "voices": [],
    "characters": [BO],
    # (as the Studio lists them: not by group; Home files them under its headings in the Studio's order)
    "presets": [preset("haru", "Haru", "A first chat.", "people", "haru"), preset("pizza", "Tony's Pizza", "Order dinner.", "places", "personaplex", kind="service", business="Tony's Pizza", business_kind="pizza shop"),
                preset("lucia", "Lucía (Spanish)", "Practice Spanish.", "languages", "personaplex", "es"), preset("slow", "Aria", "A model not set up.", "people", "voicechat")],
}
DRAFT = {"label": "Bakery Betty", "hint": "Order a birthday cake.", "language": "en", "speak_first": True, "voice": None, "engine": "personaplex", "kind": "service",
         "business": "Betty's Bakery", "business_kind": "bakery", "topic": "", "own_voice": None, "voice_preset": None,
         "personaplex": "You work for Betty's Bakery which is a bakery and your name is Betty. Information: Cakes are $30. Order two days ahead.",
         "card": {"name": "Betty", "persona": "Betty runs a small bakery. Cakes are $30, ordered two days ahead.", "gender": "female", "backchannel": "mid",
                  "relationship": "The other person is a customer.", "situation": "Someone calls to order a cake."}}


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def answer(self, code, value):
        body = b"" if value is None else json.dumps(value).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def handle_one(self, method):
        n = int(self.headers.get("Content-Length") or 0)
        try: body = json.loads(self.rfile.read(n)) if n else None
        except ValueError: body = "not JSON"
        seen.append((method, self.path, self.headers.get("Authorization", ""), body))
        if self.headers.get("Authorization") != "Bearer " + KEY: return self.answer(401, {})
        own = LISTING["characters"]
        if method == "GET" and self.path == "/v1/calls":
            return self.answer(STUDIO["status"], {**LISTING, "gpu": STUDIO["gpu"], "busy": STUDIO["busy"]} if STUDIO["status"] == 200 else {})
        if method == "POST" and self.path == "/v1/calls/characters/draft":
            if STUDIO["draft"] != 200: return self.answer(STUDIO["draft"], {"detail": "The Studio's writer did not answer. Try again in a little while."})
            so_far = (body or {}).get("so_far")
            return self.answer(200, {"character": {**DRAFT, **({"label": so_far["label"]} if so_far and so_far.get("label") else {})}})
        if method == "POST" and self.path == "/v1/calls/characters":
            if not (isinstance(body, dict) and body.get("label") and isinstance(body.get("card"), dict)): return self.answer(422, {"detail": [{"msg": "no"}]})
            made = {**body, "id": "%012x" % (0xabc000000000 + len(own)), "created": 1}
            own.insert(0, made)
            return self.answer(201, made)
        cid = self.path.rsplit("/", 1)[-1]
        i = next((i for i, c in enumerate(own) if c["id"] == cid), None)
        if self.path.startswith("/v1/calls/characters/") and i is not None:
            if method == "PUT": own[i] = {**own[i], **body}; return self.answer(200, own[i])
            if method == "DELETE": del own[i]; return self.answer(204, None)
        self.answer(404, {"detail": "No such character."})

    def do_GET(self): self.handle_one("GET")
    def do_POST(self): self.handle_one("POST")
    def do_PUT(self): self.handle_one("PUT")
    def do_DELETE(self): self.handle_one("DELETE")


srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
URL = "http://127.0.0.1:%d/v1/calls" % srv.server_address[1]

tmp = tempfile.mkdtemp(prefix="talk-")
sec = f"{tmp}/sec"
os.makedirs(f"{sec}/grants", mode=0o700)
with open(f"{sec}/voice.env", "w") as f: f.write("API_KEY=%s\nCALLS_LIST_URL=%s\nCALLS_URL=ws://127.0.0.1:9/v1/calls/live\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n" % (KEY, URL))   # (never the real Studio with a stand-in key)
with open(f"{sec}/grants/talk", "w") as f: f.write("keys=voice.env:API_KEY llm.env:API_KEY llm.env:KEY\nhost=api.abvstudio.net 127.0.0.1\n")   # (the test's server)
for p in (f"{sec}/voice.env", f"{sec}/grants/talk"): os.chmod(p, 0o600)
with open(f"{tmp}/duplex.py", "w") as f: f.write('''
import os, sys
log = open(sys.argv[1], "a")
a = sys.argv[2:]
log.write("args %s\\n" % " ".join(a)); log.flush()
def say(l): print(l, flush=True)
say("state ringing")
if os.path.exists(sys.argv[1] + ".busy"):
    say("err The Studio is busy with a picture. Try again in a little while."); say("ended"); sys.exit(0)
say("state listening")
say("state speaking")
say("agent Hi there, welcome to Tony's Pizza!")
say("agent How can I help you today?")
say("state listening")
say("state speaking")
say("agent We have cheese, pepperoni, veggie and Hawaiian.")
while True:
    l = sys.stdin.readline()
    if not l: break
    log.write("in " + l); log.flush()
    if l.strip() == "end": break
say("note call over: hung up here; 12 s live, 0 gaps")
say("ended")
''')
with open(f"{tmp}/duplex", "w") as f: f.write('#!/bin/sh\nexec python3 -I "%s/duplex.py" "%s/duplex.log" "$@"\n' % (tmp, tmp))
os.chmod(f"{tmp}/duplex", 0o755)
def dl(): return open(f"{tmp}/duplex.log").read() if os.path.exists(f"{tmp}/duplex.log") else ""

ENV = {"CYBERSLATE_HEADSET": "60 100 1 6", "CYBERSLATE_DUPLEX_CMD": f"{tmp}/duplex", "CYBERSLATE_WIFI_IF": "lo0", "CYBERSLATE_FAKE_IP": "10.0.0.5", "CYBERSLATE_SECRETS": sec}
s = drive.Slate("talk", host=host, env=ENV, wait=3.0)
def shot(name):
    if shots: os.makedirs(shots, exist_ok=True); s.shot(f"{shots}/{name}.png")
def kept(): return json.load(open(f"{s.home}/talk/contacts.json"))["contacts"] if os.path.exists(f"{s.home}/talk/contacts.json") else []

def studio(): return json.load(open(f"{s.home}/talk/contacts.json")).get("studio", {}) if os.path.exists(f"{s.home}/talk/contacts.json") else {}
def reqs(method, path): return [r for r in seen if r[0] == method and r[1] == path]
INFO = 698   # a row's ⓘ

# Rows (design units): the list starts at 96; a heading is 48, a row 104. Yours: Uncle Bo 144–248. People: Haru
# 296–400, Aria 400–504. Places to call: Tony's Pizza 552–656. Other languages: Lucía 704–808.
check("Home asks the Studio with the system's key", seen and seen[0][:3] == ("GET", "/v1/calls", "Bearer " + KEY))
K = kept()
check("…and keeps who can be called, the person's own first, with what the Studio said of each and of itself",
      [c["id"] for c in K] == ["0123456789ab", "haru", "pizza", "lucia", "slow"] and K[0]["own"] and not K[1]["own"] and K[2]["raw"]["business"] == "Tony's Pizza"
      and [g["id"] for g in studio()["groups"]] == ["people", "places", "languages"] and len(studio()["engines"]) == 4)
check("the key is nowhere in the app's folder", KEY not in "".join(open(p, errors="replace").read() for p in glob.glob(f"{s.home}/talk/**", recursive=True) if os.path.isfile(p)))
shot("talk-home")
s.tap(300, 604, 3.0)                      # Tony's Pizza, under "Places to call"
check("a row: a call with that contact, answered by its own model (`cyberslate-duplex call pizza`)", dl().startswith("args call pizza\n"))
check("…as the system's one call", s.logged("call: Talk (the Studio's pizza)"))
ses = sorted(glob.glob(f"{s.home}/talk/sessions/*.jsonl"))
L = [json.loads(l) for l in open(ses[0])] if ses else []
check("the model's words in the session's file, a run of them a line",
      len(L) >= 2 and L[0].get("contact") == "pizza" and L[0].get("name") == "Tony's Pizza" and L[1] == {"who": "agent", "text": "Hi there, welcome to Tony's Pizza! How can I help you today?"})
shot("talk-call")
s.tap(618, 968, 1.5)                      # Mute (at the foot)
check("Mute: silence instead of the mic", "in mute 1" in dl())
shot("talk-muted")
s.tap(618, 968, 1.5)
check("…and back", "in mute 0" in dl())
STUDIO["gpu"] = "a picture"               # the Studio's GPU in use by the time the call is over
s.tap(60, 44, 3.0)                        # ‹ End
check("‹ End ends the call", "in end" in dl() and s.logged("call: ended (Talk)"))
s.tap(40, 44, 3.0)                        # ‹ (out of the call: Home)
check("the helper's own account of the call's sound is in the log, not on the screen or in the session",
      s.logged("call: call over: hung up here; 12 s live, 0 gaps") and "call over" not in open(ses[0]).read())
check("…and Home asks again (the line may be taken now)", len(reqs("GET", "/v1/calls")) >= 2)

# What stops a call: said at the foot, the Studio asked again.
n = dl().count("args ")
s.tap(300, 348, 2.5)                      # Haru
check("the Studio's GPU in use: said at the foot, and no call placed", dl().count("args ") == n)
check("…and the Studio is asked again at that tap", len(reqs("GET", "/v1/calls")) >= 3)
shot("talk-gpu-busy")
STUDIO["gpu"] = None
s.tap(300, 348, 2.5)                      # Haru: still what it knew (busy); it asks again and hears the GPU is free
open(f"{tmp}/duplex.log.busy", "w").close()   # free when asked, taken when called: the helper's busy line
s.tap(300, 348, 3.0)                      # Haru
check("a busy line: the call is tried and ends by itself", dl().count("args call haru") == 1 and s.logtext().count("call: ended (Talk)") == 2)
shot("talk-busy-line")
os.unlink(f"{tmp}/duplex.log.busy")
STUDIO["status"] = 503                    # the Studio not reachable: the list it gave last, still callable
s.tap(40, 44, 3.0)                        # ‹ (Home asks again: 503)
check("the Studio down: the kept list stays", [c["id"] for c in kept()][:2] == ["0123456789ab", "haru"] and s.logged("talk: The Studio answered 503"))
shot("talk-kept-list")
s.tap(300, 196, 3.0)                      # Uncle Bo (one's own: twelve hex digits)
check("…and one of the person's own can be called from it", "args call 0123456789ab" in dl())
STUDIO["status"] = 200
s.tap(60, 44, 2.0); s.tap(40, 44, 3.0)    # ‹ End, then ‹ (Home asks again: the Studio is back)

# A contact's page: who answers, chosen there and kept.
s.tap(INFO, 604, 2.0)                     # Tony's Pizza's ⓘ
shot("talk-contact")
def answers(): return json.load(open(f"{s.home}/talk/answers.json")) if os.path.exists(f"{s.home}/talk/answers.json") else {}
s.tap(205, 240, 1.5)                      # Answered by: Haru-4B
check("a contact's page: who answers is chosen there, and kept", answers() == {"pizza": "haru"})
s.tap(379, 846, 3.0)                      # Call
check("…and a call from it is answered by that one (`--engine haru`)", "args call pizza --engine haru\n" in dl())
s.tap(60, 44, 2.0); s.tap(40, 44, 2.5)    # ‹ End (the call ends), ‹ (its page again)
s.tap(553, 240, 1.5)                      # PersonaPlex-7B: its own again
check("…its own model chosen again: nothing kept", answers() == {})

# One of the Studio's contacts made one's own: the editor, the kind's rows.
s.tap(379, 952, 2.0)                      # Make my own from this
shot("talk-edit")
s.tap(379, 223, 2.0)                      # The place's name
shot("talk-field")
s.type(" Two")
s.tap(509, 44, 2.0)                       # Done
s.tap(509, 44, 3.0)                       # Save
made = reqs("POST", "/v1/calls/characters")
B = made[0][3] if made else {}
check("Make my own from this, a name typed, Save: a new contact goes to the Studio with the system's key, listed by the place's name",
      len(made) == 1 and made[0][2] == "Bearer " + KEY and (B.get("kind"), B.get("business"), B.get("label"), B.get("business_kind")) == ("service", "Tony's Pizza Two", "Tony's Pizza Two", "pizza shop"))
check("…with the card it was made from, and no text for PersonaPlex left from the old name (the Studio writes it again)",
      B.get("card", {}).get("persona") == "Tony's Pizza is someone to call. Friendly and quick." and B.get("personaplex") == "" and B.get("engine") == "personaplex" and B.get("speak_first") is True
      and "id" not in B and "group" not in B)
K = kept()
check("…and it is the first of the person's own, its page in front", K[0]["id"] == "abc000000001" and K[0]["own"] and K[0]["name"] == "Tony's Pizza Two")
shot("talk-contact-own")
s.tap(379, 856, 2.0)                      # Edit
s.tap(612, 678, 1.5)                      # They are: A man
s.tap(509, 44, 3.0)                       # Save
put = reqs("PUT", "/v1/calls/characters/abc000000001")
check("Edit, a choice changed, Save: the contact is changed at the Studio", len(put) == 1 and put[0][3]["card"]["gender"] == "male" and put[0][3]["business"] == "Tony's Pizza Two"
      and kept()[0]["raw"]["card"]["gender"] == "male")
s.tap(379, 956, 1.5)                      # Delete this contact -> confirm card in upper half
shot("talk-delete-armed")
check("Delete: one tap deletes nothing", not [r for r in seen if r[0] == "DELETE"])
s.tap(379, 956, 1.5)                      # second tap in same spot (outside card): cancels
s.tap(379, 956, 1.5)                      # open confirm card again
s.tap(519, 502, 3.0)                      # confirm card's Delete
check("…confirm card deletes: gone at the Studio and from the list, Home in front", len(reqs("DELETE", "/v1/calls/characters/abc000000001")) == 1 and [c["id"] for c in kept()][:2] == ["0123456789ab", "haru"])

# A new contact, said in a line: the Studio's language model writes it.
s.tap(534, 44, 2.0)                       # +
shot("talk-new")
STUDIO["draft"] = 503
s.type("a bakery that takes cake orders")
s.tap(509, 44, 3.0)                       # Write it: the Studio's writer is away
drafts = reqs("POST", "/v1/calls/characters/draft")
check("New, a line typed, Write it: the Studio is asked to write the contact", len(drafts) == 1 and drafts[0][3] == {"about": "a bakery that takes cake orders", "language": "en"})
check("…its writer away: said, the line still there, nothing made", len(reqs("POST", "/v1/calls/characters")) == 1)
STUDIO["draft"] = 200
s.tap(509, 44, 3.0)                       # Write it
shot("talk-drafted")
s.tap(509, 44, 3.0)                       # Save
made = reqs("POST", "/v1/calls/characters")
B = made[-1][3] if len(made) == 2 else {}
check("…written: the editor opens on it, and Save keeps it as it was written, PersonaPlex's text in its trained shape",
      len(reqs("POST", "/v1/calls/characters/draft")) == 2 and (B.get("label"), B.get("kind"), B.get("business")) == ("Betty's Bakery", "service", "Betty's Bakery")
      and str(B.get("personaplex", "")).startswith("You work for Betty's Bakery which is a bakery and your name is Betty. Information:") and kept()[0]["name"] == "Betty's Bakery")
shot("talk-home-own")

# An editor's "Have the Studio write what is empty": what is there is sent, what was empty takes its words.
s.tap(INFO, 300, 2.0)                     # Uncle Bo's ⓘ (Yours: Betty's Bakery 144–248, Uncle Bo 248–352)
s.tap(379, 856, 2.0)                      # Edit
s.tap(612, 136, 1.5)                      # the kind: A teacher (what PersonaPlex was told is written again)
shot("talk-edit-teacher")
s.tap(379, 926, 3.0)                      # Have the Studio write what is empty
fills = reqs("POST", "/v1/calls/characters/draft")
check("the editor's \"Have the Studio write what is empty\": the contact so far is sent", len(fills) == 3 and fills[-1][3].get("so_far", {}).get("kind") == "teacher"
      and fills[-1][3]["so_far"]["label"] == "Uncle Bo" and fills[-1][3]["so_far"]["personaplex"] == "")
s.tap(379, 835, 2.0)                      # Voice (answered by PersonaPlex: its own voices)
shot("talk-voice")
s.tap(379, 354, 2.0)                      # Natural male 2
s.tap(205, 750, 1.5)                      # Answered by: Haru-4B
s.tap(379, 835, 2.0)                      # Voice (answered by Haru: the speech server's, in the contact's language)
s.tap(379, 486, 2.0)                      # George (British)
s.tap(509, 44, 3.0)                       # Save
put = reqs("PUT", "/v1/calls/characters/0123456789ab")
P = put[0][3] if put else {}
check("…and only what was empty takes the Studio's words", len(put) == 1 and P["hint"] == "Tells terrible jokes, loves fishing" and P["card"]["persona"] == "Bo is 52 and lives by a lake."
      and P["personaplex"].startswith("You work for Betty's Bakery") and P["kind"] == "teacher")
check("a voice is chosen from those of who answers: PersonaPlex's own, then with Haru one of the speech server's in the contact's language",
      (P.get("engine"), P.get("own_voice"), P.get("voice_preset"), P.get("voice")) == ("haru", "bm_george", None, None))
s.tap(40, 44, 2.0)
if os.environ.get("TALK_TEST_LOG"): print(s.logtext()[-int(os.environ["TALK_TEST_LOG"]):])
if not all(ok): print(s.logtext()[-3000:], dl(), seen)
s.close()
shutil.rmtree(tmp, ignore_errors=True)
print("all as expected" if all(ok) else "%d FAILED" % ok.count(False))
sys.exit(0 if all(ok) else 1)
