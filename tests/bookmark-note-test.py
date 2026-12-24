#!/usr/bin/env python3
"""
tests/bookmark-note-test.py — a bookmark's note from the awake player (src/shell/player_ui.c's card, over Podcasts'
player: src/apps/audio/app_audiobooks.c), by touches on the Mac, the player stood in for by a script that writes
down what it is told and makes a clip when asked for one. The ribbon with + keeps the place in the player's own marks
file (FILE, MS, WHEN, NOTE, LABEL, CLIP a line) and its minute as a clip, nothing of it in Journal; its card's Add a
note pauses what plays while the note is typed, and Save puts it on that bookmark and plays on. The card's bin, and ×
in Audio's Clips, each ask first in a card whose Delete takes the bookmark out, its clip with it.
  The same card over Books' Listen (src/apps/books/reader_player.c), the voice stood in for by tests/fake-tts.py: the
bookmark is the sentence being said, in the book's own marks file (CH, BLK, WI, WHEN, SNIPPET, NOTE a line); its note
and its bin, and the player's list of bookmarks.
Usage: python3 -I tests/bookmark-note-test.py [BUILD_DIR/cyberslate-host]
"""
import atexit, os, shutil, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT
host = sys.argv[1] if len(sys.argv) > 1 else None
ok = []
def check(n, g, why=""): ok.append(bool(g)); print(("ok   " if g else "FAIL ") + n + ("" if g else "   " + str(why)[-400:]))

tmp = tempfile.mkdtemp(prefix="bookmark-note-")
# the player: `clip FILE FROM TO OUT` makes OUT; otherwise it says a headset is there, writes down what it is told,
# and is where it was told to go
open(f"{tmp}/play", "w").write(f"""#!/bin/sh
[ "$1" = clip ] && {{ echo clip > "$5"; exit 0; }}
echo ready; echo "out 1 Test Buds"
while IFS= read -r line; do
  echo "$line" >> "{tmp}/play.log"
  set -- $line
  case "$1" in go) echo "file $2 600000"; echo "pos $2 $3" ;; quit) exit 0 ;; esac
done
""")
os.chmod(f"{tmp}/play", 0o755)
def told(): return open(f"{tmp}/play.log").read().split() if os.path.exists(f"{tmp}/play.log") else []

EPISODE, ID = "The North Wall", "a077d29a85bb69e5"   # (the seed's)
# controls with no words of their own: the player's ribbon with + (app_audiobooks.c's HOT_MARK), the card's bin
# (player_ui.c's HOT_MC_DEL), Clips' first row's × (app_audio.c's HOT_AU_ACT0), and of the dock's two "30s" the one
# that skips on (the right button pressed twice: ui.h's HOT_DOCK0 + 1 * 3 + 1)
MARK, BIN, ROW_X, FWD30 = 74, 3, 3000, 9014
s = Slate("audio", host=host, env={"CYBERSLATE_PLAY_CMD": f"{tmp}/play"})
atexit.register(lambda: (s.close(), shutil.rmtree(tmp, ignore_errors=True)))
def marks():   # (the player's own file, a bookmark a line, its fields)
    try: return [l.split("\t") for l in open(f"{s.home}/podcasts/{ID}.marks").read().splitlines()]
    except OSError: return []
def clips(): return sorted(f for f in os.listdir(f"{s.home}/podcasts/clips") if f.startswith(ID))
def journal():
    inbox = f"{s.home}/journal/inbox"
    return open(f"{s.home}/journal/journal.jsonl").read(), os.listdir(inbox) if os.path.isdir(inbox) else []
def on(screen): return s.wait_for(lambda: s.seen().screen == screen, 6)
before = journal()

s.press(EPISODE, wait=0.2)
up = on("audiobook") and s.wait_for(lambda: "go" in told(), 8)
s.press_id(MARK, wait=0.2)
m = marks()
clip = m[0][5] if m and len(m[0]) == 6 else None
check("the ribbon with +: a bookmark in the player's own file, the episode named in it, its minute a clip; and its card",
      up and on("player_mark") and s.sees("Bookmarked at 0:00") and len(m) == 1 and len(m[0]) == 6 and m[0][:2] == ["0", "0"]
      and m[0][3] == "" and EPISODE in m[0][4] and s.wait_for(lambda: clips() == [clip]), f"{s.seen().screen} {m} {clips()}")
check("… nothing of it handed to Journal", journal() == before, journal()[1])
s.press("Add a note", wait=0.2)
check("Add a note: a field, and what plays is paused while it is typed", on("field") and s.sees("Your note on this bookmark.")
      and s.wait_for(lambda: told()[-1:] == ["pause"]), f"{s.seen().screen} {told()[-3:]}")
s.line("type kittiwake", 0.3)
s.press("Save", wait=0.2)
check("Save: the note is on that bookmark, the card closed with the field, and it plays on",
      s.wait_for(lambda: [x[3] for x in marks()] == ["kittiwake"]) and on("audiobook") and s.wait_for(lambda: told()[-1:] == ["resume"])
      and EPISODE in marks()[0][4], f"{marks()} {s.seen().screen} {told()[-3:]}")

s.press_id(FWD30, wait=0.2)
there = s.wait_sees("0:30")
s.press_id(MARK, wait=0.2)
second = on("player_mark") and s.wait_for(lambda: len(clips()) == 2)
s.press_id(BIN, wait=0.2)
check("a second bookmark's bin asks first, in a card: both still there",
      there and second and on("confirm") and s.sees("Delete this bookmark?") and [x[1] for x in marks()] == ["0", "30000"], f"{s.seen().screen} {marks()}")
s.press("Delete", wait=0.2)
check("… its Delete: that one taken back, and its clip; the first still there with its note",
      s.wait_for(lambda: [x[1:4:2] for x in marks()] == [["0", "kittiwake"]]) and clips() == [clip] and s.logged("audiobooks: bookmark taken back")
      and on("audiobook"), f"{marks()} {clips()} {s.seen().screen}")

s.back(); s.press("Clips", wait=0.2)
listed = s.wait_sees(f"— {EPISODE}") and any("kittiwake" in w for w in s.seen().words())
s.press_id(ROW_X, wait=0.2)   # (the newest is its first row)
check("Audio's Clips lists it, with its note; its × asks first: still there", listed and on("confirm") and len(marks()) == 1, f"{s.seen().words()[:30]} {marks()}")
s.press("Delete", wait=0.2)
check("… its Delete: out of the player's file and off the list, its clip with it",
      s.wait_for(lambda: marks() == [] and clips() == []) and s.logged("podcasts: a bookmark deleted") and on("audio")
      and not any("kittiwake" in w for w in s.seen().words()), f"{marks()} {clips()} {s.seen().words()[:30]}")
s.close()

# ---- Books' Listen: the same card, over the voice reading a book ----
# its ribbon with + and its list (reader_player.c's HOT_PL_MARK, HOT_PL_MARKS)
RA_MARK, RA_MARKS = 9, 10
SAID = f"{tmp}/tts.log"
s = Slate("books", host=host, env={"CYBERSLATE_TTS_CMD": f"{ROOT}/tests/fake-tts.py", "FAKE_TTS_LOG": SAID, "FAKE_TTS_WORD_S": "0.25"})
def voice(): return [l.split()[0] for l in open(SAID).read().splitlines() if l] if os.path.exists(SAID) else []
def marks():
    d = f"{s.home}/books"
    return [l.split("\t") for f in sorted(os.listdir(d)) if f.endswith(".marks") for l in open(f"{d}/{f}").read().splitlines()]
seeded = marks()
def mine(): return [m for m in marks() if m not in seeded]
s.press("Glaze"); s.press("Listen", wait=0.2)
up = on("player") and s.wait_for(lambda: "sayx" in voice(), 8)
s.press_id(RA_MARK, wait=0.2)
m = mine()
check("Listen's ribbon with +: the sentence being said is a bookmark in the book's own file, and the card is up over the voice",
      up and on("player_mark") and s.sees("Bookmarked at") and len(m) == 1 and len(m[0]) == 5 and m[0][4] != "" and "pause" not in voice(),
      f"{s.seen().screen} {m} {voice()[-5:]}")
s.press("Add a note", wait=0.2)
check("… Add a note: a field, and the voice is paused while it is typed", on("field") and s.sees("Your note on this bookmark.")
      and s.wait_for(lambda: [v for v in voice() if v in ("pause", "resume")] == ["pause"]), f"{s.seen().screen} {voice()[-5:]}")
s.line("type guillemot", 0.3)
s.press("Save", wait=0.2)
check("… Save: the note is on that bookmark, its place and its words as they were, the card closed with the field, and the voice reads on",
      s.wait_for(lambda: mine() == [m[0] + ["guillemot"]]) and on("player")
      and s.wait_for(lambda: [v for v in voice() if v in ("pause", "resume")] == ["pause", "resume"]), f"{m} {mine()} {s.seen().screen} {voice()[-5:]}")

first = mine()
s.press_id(FWD30, wait=0.2)
s.press_id(RA_MARK, wait=0.2)
two = on("player_mark") and len(mine()) == 2 and mine()[1][:3] != first[0][:3]
s.press_id(BIN, wait=0.2)
check("a second bookmark there, its bin asks first, in a card: both still there",
      two and on("confirm") and s.sees("Delete this bookmark?") and len(mine()) == 2, f"{s.seen().screen} {mine()}")
s.press("Delete", wait=0.2)
check("… its Delete: that one taken back, the first still there with its note, the player in front",
      s.wait_for(lambda: mine() == first) and s.logged("listen: bookmark taken back: done") and on("player"), f"{mine()} {s.seen().screen}")
s.press_id(RA_MARKS); s.press("Bookmarks")
check("the player's Bookmarks lists it with its note", s.seen().screen == "contents" and any("guillemot" in w for w in s.seen().words()), s.seen().words()[:30])
print("all as expected" if all(ok) else "NOT as expected")
sys.exit(0 if all(ok) else 1)
