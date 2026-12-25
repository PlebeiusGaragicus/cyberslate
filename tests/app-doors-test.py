#!/usr/bin/env python3
"""
tests/app-doors-test.py — one app reaching another, or a service, through src/shell/os.h, by touches on the Mac:
Audiobooks' + (the LocalSend card for audio; YouTube, over the library), Settings › Screensaver › Photo with none
chosen (Photos, to pick one), and Bitchat's title (Messages' protocols).
Usage: python3 -I tests/app-doors-test.py [BUILD_DIR/cyberslate-host]
"""
import os, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-300:]))
ADD = 62                # src/apps/audio/app_audiobooks.c: the library's + (HOT_ADD)
PHOTO = 12              # src/shell/settings/app_screensaver.c: Photo's card (HOT_MODE0 + SS_PHOTO)
SWITCH = 7305           # src/apps/messages/app_bitchat.c: the title's pill (HOT_SWITCH)

s = Slate("audiobooks", host=host, env={"CYBERSLATE_ALL_APPS": "1", "CYBERSLATE_FAKE_IP": "127.0.0.1"})
s.press_id(ADD)
rows = [s.sees(w) for w in ("Search YouTube", "Over Wi-Fi", "From the LocalSend app", "Direct Wi-Fi hotspot")]
check("Audiobooks' + offers its four ways", s.seen().screen == "audiobook_source" and all(rows), s.seen().words())
s.press("From the LocalSend app")
check("LocalSend: the receive card, for audio", s.wait_sees("Audiobooks wants audio files"), s.seen().words())
s.close()

s = Slate("audiobooks", host=host, env={"CYBERSLATE_ALL_APPS": "1"})
s.press_id(ADD); s.press("Search YouTube")
check("Search YouTube: the app opens over the library", s.wait_for(lambda: s.seen().screen == "youtube"), s.seen().screen)
s.close()

s = Slate("screensaver", host=host)
s.press_id(PHOTO)
check("Screensaver › Photo, none chosen: Photos opens to pick one", s.wait_for(lambda: s.seen().screen == "photos"), s.seen().screen)
s.close()

with tempfile.TemporaryDirectory() as seed:
    os.makedirs(f"{seed}/config")
    with open(f"{seed}/config/messages.conf", "w") as f: f.write("proto=bitchat\nbitchat=1\n")
    s = Slate("bitchat", host=host, seed=seed)
    s.press_id(SWITCH)
    check("Bitchat's title opens the protocols, both in it", s.wait_sees("Messaging protocol", 4.0) and s.sees("White Noise") and s.sees("Bitchat"),
          s.seen().words())
    s.close()
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
