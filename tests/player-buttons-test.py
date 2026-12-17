#!/usr/bin/env python3
"""
tests/player-buttons-test.py — centralized AVRCP headset media button routing under cyberslate-btd and shared
PlayerSession / PlayerTimer / PlayerSleepCard behavior across Audiobooks, Podcasts, Pink Noise, and Python Music:
  1. Audiobooks (btd active): hpbutton 1 (Pause), 0 (Play), 3 (Next), 4 (Prev) route centrally through
     cyberslate.c:headphones -> ab_media_button without the play helper emitting "button N"; Sleep Timer card
     (PlayerSleepCard) picks 15 min cleanly.
  2. Audiobooks (legacy mode, no btd socket): hpbutton 1/3 yield when a play helper is running (no double-fire).
  3. Pink Noise (btd active): hpbutton 1/0 pause and resume via pinknoise_media_button; Sleep Timer card picks
     15 min and saves pinknoise.conf atomically with all four keys; volume + updates vol cleanly.
  4. Podcasts mini-player ⏯ click: tapping the header mini-player ⏯ triggers ab_toggle_play_tap() (sends `click`).
  5. Python Music app (btd active): hpbutton 3 (Next) routes via pyapp_play_media_button to advance to the next track
     even though the play helper never emits "button 3".
Usage: python3 -I tests/player-buttons-test.py [BUILD_DIR/cyberslate-host]
"""
import os, shutil, socket, sys, tempfile, threading, time
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, f"{root}/tests")
import drive

host = sys.argv[1] if len(sys.argv) > 1 else f"{root}/.build/cyberslate/cyberslate-host"
ok = []
def check(n, g, why=""):
    ok.append(bool(g))
    print(("ok   " if g else "FAIL ") + n + ("" if g or not why else "   " + str(why)[:400]))

def wait_for(fn, secs=6.0):
    t = time.time()
    while time.time() - t < secs:
        if fn(): return True
        time.sleep(0.15)
    return False

class MockBtd:
    """Minimal UNIX socket responder so btd_active() == 1 and btd_cmd('status') succeeds."""
    def __init__(self, path):
        self.path = path
        self.stop_ev = threading.Event()
        if os.path.exists(path): os.unlink(path)
        self.srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.srv.bind(path)
        self.srv.listen(8)
        self.srv.settimeout(0.2)
        self.t = threading.Thread(target=self._run, daemon=True)
        self.t.start()

    def _run(self):
        while not self.stop_ev.is_set():
            try: conn, _ = self.srv.accept()
            except socket.timeout: continue
            except OSError: break
            try:
                conn.settimeout(0.5)
                req = conn.recv(256).decode("utf-8", "replace").strip()
                if req == "status":
                    conn.sendall(b"ok power=on state=2 count=1 name=TestPhones route=both\n")
                elif req == "ping":
                    conn.sendall(b"ok pong\n")
                else:
                    conn.sendall(b"ok\n")
            except OSError:
                pass
            finally:
                try: conn.close()
                except OSError: pass

    def close(self):
        self.stop_ev.set()
        try: self.srv.close()
        except OSError: pass
        self.t.join(timeout=2)
        if os.path.exists(self.path): os.unlink(self.path)

tmp = tempfile.mkdtemp(prefix="pbtn-test-")
kd = f"{tmp}/kd"
os.makedirs(f"{kd}/bin", exist_ok=True)
drive.make_cs_dir(kd, root, skip=("bin",))
btd_sock = f"{tmp}/btd.sock"
btd = MockBtd(btd_sock)

play_log = f"{tmp}/play.log"
play_cmd = f"{kd}/bin/cyberslate-play"
open(play_cmd, "w").write(f'''#!/bin/sh
echo ready
echo "out 1 TestPhones"
while read l; do
    echo "$l" >> '{play_log}'
    set -- $l
    case "$1" in
        go) echo "file $2 600000"; echo "pos $2 $3" ;;
    esac
done
''')
os.chmod(play_cmd, 0o755)

noise_log = f"{tmp}/noise.log"
noise_cmd = f"{kd}/bin/cyberslate-noise"
open(noise_cmd, "w").write(f'''#!/bin/sh
echo ready
echo "out 1 TestPhones"
while read l; do
    echo "$l" >> '{noise_log}'
done
''')
os.chmod(noise_cmd, 0o755)

def read_f(p): return open(p).read() if os.path.exists(p) else ""

try:
    # 1. Audiobooks under cyberslate-btd: centralized AVRCP routing + shared PlayerSleepCard
    open(play_log, "w").close()
    s = drive.Slate("audiobooks", host=host, env={
        "CYBERSLATE_DIR": kd,
        "CYBERSLATE_BTD_SOCK": btd_sock,
        "CYBERSLATE_PLAY_CMD": play_cmd,
    }, wait=2.0)
    try:
        s.tap(200, 220, 1.2)   # first audiobook cassette -> plays
        check("audiobooks: playback started", wait_for(lambda: "\ngo " in read_f(play_log)), read_f(play_log))
        s._line("hpbutton 1"); s.wait(0.6)   # Pause
        check("audiobooks (btd): Pause routed centrally",
              s.logged("audiobooks: headphone button 1") and "pause\n" in read_f(play_log), s.logtext()[-400:])
        s._line("hpbutton 0"); s.wait(0.6)   # Play -> resume
        check("audiobooks (btd): Play resumes centrally",
              s.logged("audiobooks: headphone button 0") and "resume\n" in read_f(play_log), read_f(play_log))
        n_go = read_f(play_log).count("\ngo ")
        s._line("hpbutton 3"); s.wait(0.6)   # Next -> skip forward
        s._line("hpbutton 4"); s.wait(0.6)   # Prev -> skip back
        check("audiobooks (btd): Next and Prev skip centrally",
              s.logged("audiobooks: headphone button 3") and s.logged("audiobooks: headphone button 4")
              and read_f(play_log).count("\ngo ") >= n_go + 2, read_f(play_log))
        # Sleep timer card (PlayerSleepCard): tap moon pill -> tap 15 min
        s.tap(684, 922, 0.8)
        s.tap(540, 576, 0.8)
        check("audiobooks: PlayerSleepCard picks 15 min", s.logged("audiobooks: sleep timer 15 min"), s.logtext()[-400:])
    finally:
        s.close()

    # 2. Audiobooks under legacy stack (no btd socket): headphones() yields to helper stdout (no double-fire)
    open(play_log, "w").close()
    s = drive.Slate("audiobooks", host=host, env={
        "CYBERSLATE_DIR": kd,
        "CYBERSLATE_BTD_SOCK": f"{tmp}/no-btd.sock",
        "CYBERSLATE_PLAY_CMD": play_cmd,
    }, wait=2.0)
    try:
        s.tap(200, 220, 1.2)
        wait_for(lambda: "\ngo " in read_f(play_log))
        s._line("hpbutton 1"); s._line("hpbutton 3"); s.wait(0.6)
        check("audiobooks (legacy): hpbutton yields when play helper runs",
              not s.logged("audiobooks: headphone button") and "pause\n" not in read_f(play_log), s.logtext()[-400:])
    finally:
        s.close()

    # 3. Pink Noise under cyberslate-btd: centralized AVRCP routing + PlayerSleepCard + atomic save_conf
    open(noise_log, "w").close()
    s = drive.Slate("pinknoise", host=host, env={
        "CYBERSLATE_DIR": kd,
        "CYBERSLATE_BTD_SOCK": btd_sock,
    }, wait=2.0)
    try:
        s.tap(115, 148, 1.0)   # tap first sound tile -> adds to mix and plays
        check("pinknoise: playback started", wait_for(lambda: "play\n" in read_f(noise_log)), read_f(noise_log))
        s._line("hpbutton 1"); s.wait(0.6)   # Pause
        check("pinknoise (btd): Pause routed centrally",
              s.logged("pinknoise: headphone button 1") and "pause\n" in read_f(noise_log), read_f(noise_log))
        s._line("hpbutton 0"); s.wait(0.6)   # Play
        check("pinknoise (btd): Play toggles centrally",
              s.logged("pinknoise: headphone button 0") and read_f(noise_log).count("play\n") >= 2, read_f(noise_log))
        s.tap(596, 910, 0.8)   # Sleep timer pill
        s.tap(540, 508, 0.8)   # 15 min
        check("pinknoise: PlayerSleepCard picks 15 min", s.logged("pinknoise: sleep timer 15 min"), s.logtext()[-400:])
        s.tap(240, 910, 0.6)   # volume + (partial pill refresh + atomic save_conf)
        conf = read_f(f"{s.home}/config/pinknoise.conf")
        check("pinknoise: atomic save_conf wrote all four keys and updated vol",
              all(k in conf for k in ("mix=", "name=", "vol=", "dim=")) and "vol=80" in conf, conf)
    finally:
        s.close()

    # 4. Podcasts header mini-player ⏯ clicks (ab_toggle_play_tap)
    open(play_log, "w").close()
    s = drive.Slate("podcasts", host=host, env={
        "CYBERSLATE_DIR": kd,
        "CYBERSLATE_BTD_SOCK": btd_sock,
        "CYBERSLATE_PLAY_CMD": play_cmd,
    }, wait=2.0)
    try:
        s.tap(415, 44, 1.2)    # header mini-player ⏯ (cued seed episode)
        check("podcasts: header mini-player ⏯ sends tap click",
              wait_for(lambda: "click " in read_f(play_log)), read_f(play_log))
    finally:
        s.close()

    # 5. Python Music app under cyberslate-btd: Next routed centrally via pyapp_play_media_button
    seed = f"{tmp}/music-seed"
    shutil.copytree(f"{root}/tools/shots-seed", seed)
    lib = f"{seed}/music/library/Mix"
    os.makedirs(lib)
    open(f"{seed}/music/.pyapp", "w").close()
    for n in ("Aurora - One", "Bright  Static - Two"):
        open(f"{lib}/{n}.mp3", "wb").close()
    s = drive.Slate("music", host=host, seed=seed, env={
        "CYBERSLATE_DIR": kd,
        "CYBERSLATE_BTD_SOCK": btd_sock,
        "CYBERSLATE_PLAY_CMD": play_cmd,
        "CYBERSLATE_HEADSET": "60 100 1 6",
    }, wait=2.0)
    try:
        s.tap(300, 180, 1.5)   # Aurora - One
        check("music: first track started", wait_for(lambda: s.logged("Aurora - One.mp3")), s.logtext()[-400:])
        s._line("hpbutton 3"); s.wait(1.2)   # Next routed centrally (helper never emits "button 3")
        check("music (btd): Next routed centrally to app.play",
              wait_for(lambda: s.logged("play: headphone button 3") and s.logged("Bright  Static - Two.mp3")), s.logtext()[-500:])
    finally:
        s.close()
finally:
    btd.close()
    shutil.rmtree(tmp, ignore_errors=True)

print("all as expected" if all(ok) else f"{ok.count(False)} FAILED")
sys.exit(0 if all(ok) else 1)
