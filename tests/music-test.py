#!/usr/bin/env python3
"""
tests/music-test.py — Audio › Music (`audio:music` / `music` alias) on the Mac by real taps,
cyberslate-play stood in for by a script (`CYBERSLATE_PLAY_CMD`):
  1. the library is read from `music/library` (artist and title parsed from filenames, sorted by artist);
  2. tapping a song queues the sorted tracklist and starts playback in the full-screen Audio Player;
  3. headphone Next (`button 3`) advances to the next song in the queue;
  4. Pause in the spatial dock pauses playback cleanly;
  5. returning to `Audio › Music` and tapping `Shuffle all` starts a shuffled queue of all 5 tracks;
  6. closing `Audio` back to Apps immediately stops playback (no background audio on CyberSlate).
Usage: python3 -I tests/music-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, sys, tempfile, time
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive

host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[-400:]))

def wait_for(cond, secs=6.0):
    t = time.time()
    while time.time() - t < secs:
        if cond(): return True
        time.sleep(0.15)
    return False

tmp = tempfile.mkdtemp(prefix="music-test-")
try:
    seed = f"{tmp}/seed"
    shutil.copytree(f"{root}/tools/shots-seed", seed)
    lib = f"{seed}/music/library/Mix"
    os.makedirs(lib)
    for n in ("Cedar - Three", "Aurora - One", "Bright  Static - Two", "Delta - Four", "Notes"):
        open(f"{lib}/{n}.mp3", "wb").close()
    open(f"{lib}/cover.jpg", "wb").close()

    play_log = f"{tmp}/play.log"
    count = f"{tmp}/plays"
    play = f"{tmp}/play.sh"
    open(play, "w").write(f'''#!/bin/sh
n=$(( $(cat '{count}' 2>/dev/null || echo 0) + 1 )); echo $n > '{count}'
trap 'echo "=== closed ===" >> "{play_log}"; exit 0' TERM INT EXIT
echo "=== spawn $n ===" >> '{play_log}'
echo ready
echo "out 1 TestPhones"
while read l; do
    echo "$l" >> '{play_log}'
    set -- $l
    case "$1" in
        go)
            echo "file $2 180000"
            echo "pos $2 $3"
            if [ "$n" = 1 ] && [ "$2" = 0 ]; then
                ( sleep 0.35; echo "button 3" ) &
            fi
            ;;
        quit) exit 0 ;;
    esac
done
''')
    os.chmod(play, 0o755)

    def plog():
        try: return open(play_log, errors="replace").read()
        except OSError: return ""

    s = drive.Slate("music", host=host, seed=seed, env={"CYBERSLATE_PLAY_CMD": play}, wait=1.8)
    try:
        # Row 0 in Audio › Music (AU_LIST_Y=204, AU_ROW_H=96 -> mid y=250): Aurora - One
        s.tap(300, 250, 1.0)
        check("tapping first song queues 5 tracks (skipping cover.jpg) and plays Aurora - One",
              wait_for(lambda: "Aurora - One.mp3" in plog() and "go 0 0" in plog() and plog().count("add ") == 5),
              plog())
        check("sorted by artist (Aurora, Bright Static, Cedar, Delta, Mix/Notes)",
              plog().find("Aurora - One.mp3") < plog().find("Bright  Static - Two.mp3") < plog().find("Cedar - Three.mp3"),
              plog())

        # Headphone Next (`button 3`) skips to track 1 (Bright Static - Two)
        check("headphone Next advances to next song in Music queue",
              wait_for(lambda: "go 1 0" in plog()), plog())

        # Spatial dock forward skip `[ 30s » ]` (x=845, y=715) seeks into the current MP3 track (`go 1 30000`)
        s.tap(773, 715, 0.8)   # (the dock's skip forward)
        check("spatial dock forward skip seeks into the current MP3 track without changing tracks",
              wait_for(lambda: "go 1 30" in plog()), plog())

        # Spatial dock Pause button (center of [ ⏸ Pause ]: x=360, y=715)
        s.tap(360, 715, 0.8)
        check("spatial dock Pause sends pause",
              wait_for(lambda: "\npause\n" in plog()), plog())

        # Stateless idempotence: tapping Pause again while already paused stays paused (no resume)
        pauses_before = plog().count("\npause\n")
        resumes_before = plog().count("\nresume\n")
        s.tap(360, 715, 0.5)
        check("tapping Pause while already paused stays paused",
              plog().count("\nresume\n") == resumes_before and plog().count("\npause\n") == pauses_before, plog())

        # Spatial dock Play button (center of [ ▶ Play ]: x=660, y=715) resumes; second tap stays playing
        s.tap(660, 715, 0.8)
        check("spatial dock Play sends resume",
              wait_for(lambda: plog().count("\nresume\n") > resumes_before), plog())
        pauses_before = plog().count("\npause\n")
        s.tap(660, 715, 0.5)
        check("tapping Play while already playing stays playing",
              plog().count("\npause\n") == pauses_before, plog())

        # Back '<' to Audio › Music library: row 1 (Bright Static - Two, y=348) is active.
        # Tapping its right-side play/pause disc (x=966, y=348) pauses in place without respawning!
        s.tap(44, 44, 0.8)
        spawns_before = plog().count("=== spawn ")
        pauses_before = plog().count("\npause\n")
        s.tap(966, 348, 0.8)
        check("tapping active Music row disc pauses in place without restarting",
              wait_for(lambda: plog().count("\npause\n") > pauses_before) and plog().count("=== spawn ") == spawns_before,
              plog())

        # Tapping active Music row body (x=300, y=348) opens player without respawning from 0:00, then back '<'
        s.tap(300, 348, 0.8)
        check("tapping active Music row body opens player without restarting track",
              plog().count("=== spawn ") == spawns_before, plog())
        s.tap(44, 44, 0.8)

        # Tap 'Shuffle all' (x=906, y=176)
        s.tap(906, 176, 1.2)
        check("Shuffle all starts a fresh 5-track Music · Shuffled queue",
              wait_for(lambda: s.logged("Music · Shuffled") and "=== spawn 2 ===" in plog()),
              s.logtext())

        # Switch to Audio › Audiobooks tab (tab 1 of 5 at x=310, y=122), play first book, and pause via spatial dock
        s.tap(44, 44, 0.8)
        s.tap(310, 122, 0.8)
        s.tap(300, 250, 1.2)
        pauses_before = plog().count("\npause\n")
        s.tap(360, 715, 0.8)
        check("switching to Audiobook and tapping spatial dock Pause pauses cleanly",
              wait_for(lambda: plog().count("\npause\n") > pauses_before), plog())

        # Back '<' from player to Audio library, then '✕' to close Audio to Apps (no background audio)
        before_closes = plog().count("=== closed ===")
        s.tap(44, 44, 0.6)
        s.tap(44, 44, 1.2)
        check("closing Audio to Apps stops playback immediately",
              wait_for(lambda: plog().count("=== closed ===") > before_closes), plog())
    finally:
        s.close()
finally:
    shutil.rmtree(tmp, ignore_errors=True)

print("%d of %d" % (sum(ok), len(ok)))
sys.exit(0 if all(ok) else 1)
