#!/usr/bin/env python3
"""
tests/voice-pick-test.py — the voice picker (src/shell/voicepick.c) as Books opens it, on the Mac by presses of words: a
book listened to, its Voice panel, the narrator's voice. The Studio's list as kept (src/runtime/voices.c), a cloned
voice first; the book waits while the picker is up; a voice tapped is kept and says the sample; Done, and the book
goes on in it. A stand-in voice program (fake-tts.py) and Studio key; the Studio's address is this Mac's discard port.
Usage: python3 -I tests/voice-pick-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-300:]))

VOICE = 11                                     # the player's Voice button (reader_player.c: HOT_PL_EXPR), and the panel's Narrator ›
tmp = tempfile.TemporaryDirectory()
SAID = f"{tmp.name}/said"
s = Slate("reader", host=host,
          env={"CYBERSLATE_TTS_CMD": f"{ROOT}/tests/fake-tts.py", "FAKE_TTS_LOG": SAID, "FAKE_TTS_WORD_S": "1"},
          files={"config/voice.env": "API_KEY=stand-in\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n",
                 "cache/studio-voices.json": '{"data": [{"id": "bf_emma"}, {"id": "jf_none"}, {"id": "bm_george"},'
                                             ' {"id": "mine:3f2a", "name": "Aunt Vera", "kind": "cloned"}]}'})
def said(): return open(SAID).read().splitlines() if os.path.exists(SAID) else []
def conf(): return open(f"{s.home}/books/reader-voice.conf").read() if os.path.exists(f"{s.home}/books/reader-voice.conf") else ""
s.press("An Atlas of"); s.press("Listen")
check("the book is read in the narrator's voice", s.wait_for(lambda: any(l.startswith("sayc ") and " bm_george " in l for l in said()), 5), said())
s.press_id(VOICE); s.press_id(VOICE)
n = s.seen()
check("the picker, for the narrator's voice", n.screen == "voice-pick" and n.has("The narrator's voice"), n.words())
w = n.words()
check("the list as kept: the cloned voice first, then Kokoro's by group; none the Studio lacks", all(x in w for x in ("Aunt Vera", "George", "Emma"))
      and w.index("Your voices") < w.index("Aunt Vera") < w.index("British · men") < w.index("George") < w.index("Emma") and "Daniel" not in w, w)
check("the slate's own are not offered: the panel has them", "Joanna" not in w, w)
check("the book waits", s.logged("listen: stopped") and said()[-1] in ("stop", "fetchstop"), said()[-3:])

at = len(said())
s.press("Aunt Vera")
check("a voice tapped: kept", "narrator=mine:3f2a" in conf() and "character=bf_emma" in conf(), conf())
check("… and heard, in the sample", any(l.startswith("sayc 99") and " mine:3f2a " in l and "the best of times" in l for l in said()[at:]), said()[at:])
check("… what a cloned voice takes is said, and the picker stays", s.sees("Aunt Vera: a cloned voice's first words") and s.seen().screen == "voice-pick", s.seen().words())

at = len(said())
s.press("Done")
check("Done: the panel, with the voice's name", s.seen().screen == "voice" and s.sees("Aunt Vera"), s.seen().words())
check("… and the book goes on in it", s.wait_for(lambda: any(l.startswith("sayc ") and not l.startswith("sayc 99") and " mine:3f2a " in l for l in said()[at:]), 4), said()[at:])
s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
