#!/usr/bin/env python3
"""
tools/idle-sleep-test.py — the idle matrix (docs/plan-power.md step 2, 2026-11-20; tickets #81, #35): LEFT UNTOUCHED, THE
KINDLE IS ASKED TO SLEEP WITHIN THE LIMIT, whatever is in front, in both Button modes; and with a hold on, what the
plan's table says. On the Mac, rossini-host by real scripted taps (tools/drive.py's Slate), the limits 6 s
(ROSSINI_IDLE_SLEEP_S, ROSSINI_PAUSE_SLEEP_S), 48 cells at a time: about a minute (its two 1 min timers).

  python3 -I tools/idle-sleep-test.py [BUILD_DIR/rossini-host] [--only REGEX] [--list] [--jobs N] [--keep] [-v]

A cell = a fresh home (tools/shots-seed), one Button mode (config/button.conf: `shortcuts` tap=menu, `kindle`
tap=kindle), a screen reached by taps, then nothing. "Asked to sleep": the program ran its sleep command
(player_sleep_kindle; here ROSSINI_PAUSE_SLEEP_CMD, a line in a file) within LIMIT + MARGIN of the last touch and not
before LIMIT - 1; the log's line that says why ("…: the Kindle sleeps") is shown with -v.
  every app             the ids the program's own usage line names (app_apps.c's rapp_list: a new app is here by itself)
                        and the deep links there that need no id, opened and left; the power button's shortcuts
  every player state    Podcasts, Audiobooks, Storytime, Read Along's Listen (the player, and on the page), Pink Noise:
                        playing (never a real sleep), paused, its sleep screen up playing and paused, the sleep timer
                        run out, the episode / book ended. The sound is a stand-in rossini-play / rossini-noise /
                        rossini-tts (STANDIN below): the apps' real code, no audio. (White Noise plays nothing: an app.)
  every hold            a job (Read Along saving a book: awake while it runs, asleep after), the lock (its own 10 s),
                        SSH running and Stay on (HOOKS below: only a program that has those variables can be told);
                        a login, a job's cap, the timers by the minute: NEEDS_HOOK below
One line a cell:
  ok   NAME             as the plan says
  gap  NAME: what       not so today, and listed in KNOWN_GAPS; or not run for want of a hook. Step 2 (awake.c) empties
                        those tables
  FAIL NAME: what       not so and not listed; or listed and it passes now (take it out: the tables can't rot); or the
                        cell couldn't be set up (a tap's coordinates moved: look with --only NAME -v --keep)
tools/check.sh counts the ok and FAIL lines: gaps don't fail it. Exit 0: no FAIL.
Both limits are the same 6 s here (the plan: one setting), so a cell doesn't say WHICH of today's timers asked (the
players' 600 s or powerd's 1800 s): -v shows the line ("audiobooks: paused 6 s" / "power: untouched for powerd's …").
"""
import os, re, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Slate, ROOT

# ---- KNOWN GAPS: a cell's name (the Button mode, then what) matched by a regex, and why it fails. A cell that fails and
# matches none: FAIL; one that matches and passes: FAIL (take the line out). On 2026-11-20 (before awake.c decided) 60
# cells were here: Button: Kindle (powerd's 1800 s), Pink Noise paused under its sleep screen, White Noise and Web
# Config open, SSH with a paused player, Stay on with a paused player (NOTES 2026-11-21). Step 2 emptied it.
KNOWN_GAPS = []
# A hold a test can fake only through a variable of the program's. Its name is looked for in the program: a build
# without it prints the cells that need it as gaps ("not run, needs a hook"); one with it runs them.
HOOKS = {
    "ROSSINI_SSH_PID": "sshd's pid file, for /var/run/kssh.pid (powermenu.c:94 power_tick; no Mac test can write there)",
    "ROSSINI_STAY_FILE": "Stay on's file, for /mnt/us/sshd/stay-on (cyberslate.c:100 ssh_stay_file); sshd.sh's last-login beside it",
    "ROSSINI_JOB_CAP_S": "a job's cap (awake.c: 30 min untouched)",
}
# Cells nobody can write yet: what they need isn't in the program under any name (the names here are proposals).
# Printed as gaps. Once the name is in the program: FAIL (write the cell, drop the line).
NEEDS_HOOK = [
    ("Podcasts, Audiobooks: the sleep timer by the minute (15 min …) run out", "ROSSINI_TIMER_MIN_S",
     "the timers count real minutes (app_audiobooks.c:1732); Audiobooks' End of chapter and Pink Noise's 1 min are run"),
]

LIMIT, MARGIN, LOCK_S = 6, 5, 10   # the idle limits here; how late a sleep may be asked; the lock's own time (lockscreen.c)
MODES = {"shortcuts": "menu", "kindle": "kindle"}   # Utilities › Button: Power button shortcuts / Power button sleeps

# ---- a stand-in for rossini-play, rossini-noise and rossini-tts (their lines, no sound; every line they're sent goes
# to IDLE_TEST_HELPER_LOG). rossini-play: `pos` twice a second while it plays; IDLE_TEST_END_S: `end` after that long
# playing; IDLE_TEST_NEXT_S: the next chapter's `file` after that long. rossini-tts: tools/fake-tts.py's answers
# (IDLE_TEST_WORD_S a word said, IDLE_TEST_SAVE_S a piece saved) and, which that one hasn't, `pause` and `resume`:
# without them a paused Listen goes on "reading" (a `start` a sentence, each one a keep_awake)
STANDIN = r'''
import os, sys, threading, time
name = os.path.basename(sys.argv[0])
lock = threading.Lock()
def out(s):
    with lock:
        try: sys.stdout.write(s + "\n"); sys.stdout.flush()
        except OSError: os._exit(0)
log = open(os.environ.get("IDLE_TEST_HELPER_LOG", "/dev/null"), "a", buffering=1)
END_S, NEXT_S = float(os.environ.get("IDLE_TEST_END_S", "0")), float(os.environ.get("IDLE_TEST_NEXT_S", "0"))
st = {"on": 0, "file": 0, "ms": 0.0, "played": 0.0, "nf": 0, "nexted": 0}
def ticker():
    while True:
        time.sleep(0.5)
        if not st["on"] or name != "rossini-play": continue
        st["ms"] += 500; st["played"] += 0.5
        if END_S and st["played"] >= END_S: st["on"] = 0; out("end"); continue
        if NEXT_S and st["played"] >= NEXT_S and st["file"] + 1 < st["nf"] and not st["nexted"]:
            st["nexted"] = 1; st["file"] += 1; st["ms"] = 0; out("file %d 0" % st["file"])
        out("pos %d %.0f" % (st["file"], st["ms"]))
def voice():
    import queue
    q, saves, gen, sgen, done, paused = queue.Queue(), queue.Queue(), [0], [0], [0], [0]
    WORD, SAVE = float(os.environ.get("IDLE_TEST_WORD_S", "0.02")), float(os.environ.get("IDLE_TEST_SAVE_S", "0.002"))
    def said(secs, g):   # SECS of speech (none while paused): 0 if it was stopped meanwhile
        while secs > 0 and g == gen[0]:
            time.sleep(0.02)
            if not paused[0]: secs -= 0.02
        return g == gen[0]
    def player():
        while True:
            g, i, text = q.get()
            if not said(0.02, g): continue
            out("start %d" % i)
            if said(WORD * len(text.split()), g): out("end %d" % i)
    def saver():
        while True:
            g, text = saves.get()
            time.sleep(SAVE)
            if g != sgen[0]: continue
            done[0] += 1
            out("saved %d 0 %d" % (done[0], saves.qsize()))
    threading.Thread(target=player, daemon=True).start()
    threading.Thread(target=saver, daemon=True).start()
    out("ready 0.67 4.00 0 1"); out("out 1 Stand-in headphones"); out("cloud 1")
    for line in sys.stdin:
        line = line.rstrip("\n"); log.write(line + "\n")
        c = line.split(" ", 1)[0]
        if c == "sayc": f = line.split(" ", 9); q.put((gen[0], int(f[1]), f[9]))
        elif c == "sayx": f = line.split(" ", 7); q.put((gen[0], int(f[1]), f[7]))
        elif c == "say": f = line.split(" ", 2); q.put((gen[0], int(f[1]), f[2]))
        elif c == "stop": gen[0] += 1; paused[0] = 0; out("stopped")
        elif c == "pause": paused[0] = 1
        elif c == "resume": paused[0] = 0
        elif c == "save": saves.put((sgen[0], line))
        elif c == "savestop": sgen[0] += 1; done[0] = 0; out("saved 0 0 0")
        elif c == "quit": break
    os._exit(0)
if name == "rossini-tts": voice()
threading.Thread(target=ticker, daemon=True).start()
out("ready"); out("out 1 Stand-in headphones")
for line in sys.stdin:
    line = line.rstrip("\n"); log.write(line + "\n")
    f = line.split(" ")
    if f[0] in ("add", "part"): st["nf"] += 1
    elif f[0] == "go": st["file"], st["ms"], st["on"] = int(f[1]), float(f[2]), 1; out("file %d 0" % st["file"])
    elif f[0] in ("resume", "play"): st["on"] = 1
    elif f[0] == "pause": st["on"] = 0
    elif f[0] == "quit": break
'''


class Setup(Exception): pass   # a cell's screen wasn't reached


class World(Slate):
    """One cell's Kindle: a fresh home, the Button mode, the stand-in sound, the limits; the app started."""
    base = kd = host = None

    def __init__(self, app, mode, env=None, conf=None, hold=()):
        self.tmp = tempfile.mkdtemp(dir=World.base)
        self.home = f"{self.tmp}/home"
        shutil.copytree(f"{ROOT}/tools/shots-seed", self.home)
        os.makedirs(f"{self.home}/logs", exist_ok=True)
        for d, _, fs in os.walk(self.home):   # (the seed's own paths, as tools/shots-rossini.sh fills them in)
            for f in fs:
                p = os.path.join(d, f)
                if os.path.getsize(p) < 200000:
                    b = open(p, "rb").read()
                    if b"@HOME@" in b: open(p, "wb").write(b.replace(b"@HOME@", self.home.encode()))
        open(f"{self.home}/config/button.conf", "w").write(f"tap={MODES[mode]}\n")
        open(f"{self.home}/config/voice.env", "w").write("API_KEY=stand-in-key\nVOICE_URL=http://127.0.0.1:9/v1/audio/speech\n")   # (the Studio's key: Save for offline; VOICE_URL: never the real Studio with a stand-in key)
        for name, text in (conf or {}).items(): open(f"{self.home}/config/{name}", "w").write(text)
        self.fifo, self.log, self.slept, self.hlog = f"{self.tmp}/in", f"{self.home}/logs/kapps.txt", f"{self.tmp}/slept", f"{self.tmp}/helper.txt"
        os.mkfifo(self.fifo)
        e = dict(os.environ, KAPPS_HOME=self.home, KAPPS_DIR=World.kd, ROSSINI_SECRETS=f"{self.tmp}/sec",
                 KAPPS_BOOKS=f"{self.home}/media/books",
                 AUDIOBOOKS_DIR=f"{self.home}/media/audiobooks", PODCASTS_DIR=f"{self.home}/media/podcasts",
                 KAPPS_STORAGE_TEST="1", KAPPS_LOG=self.log, KAPPS_INPUT=self.fifo, KAPPS_SCREEN="1072x1448@300",
                 KAPPS_SHOT_LINES="1", ROSSINI_IDLE_SLEEP_S=str(LIMIT), ROSSINI_PAUSE_SLEEP_S=str(LIMIT),
                 ROSSINI_PAUSE_SLEEP_CMD=f"echo slept >> '{self.slept}'", IDLE_TEST_HELPER_LOG=self.hlog, IDLE_TEST_WORD_S="0.12")
        for k in [k for k in e if k.startswith("KAPPS_PREVIEW")]: del e[k]
        e.update(env or {})
        if "ssh" in hold:    # sshd "runs": its pid file, a live pid in it (ours)
            e["ROSSINI_SSH_PID"] = f"{self.tmp}/kssh.pid"
            open(e["ROSSINI_SSH_PID"], "w").write(f"{os.getpid()}\n")
        if "stay" in hold:   # SSH › Stay on is on
            e["ROSSINI_STAY_FILE"] = f"{self.tmp}/stay-on"
            open(e["ROSSINI_STAY_FILE"], "w").write("SSH stays on (idle-sleep-test)\n")
        if "login" in hold:  # … and sshd.sh saw a login a minute ago (its last-login, beside stay-on)
            open(f"{self.tmp}/last-login", "w").write(f"{int(time.time()) - 60}\n")
        if "stay" in hold and "login" not in hold and "stale" not in hold and "nolog" not in hold:   # (no login for 40 min)
            open(f"{self.tmp}/last-login", "w").write(f"{int(time.time()) - 2400}\n")
        if "stale" in hold:  # … set 25 h ago, no login since (and stopping SSH then: a line in a file)
            open(f"{self.tmp}/last-login", "w").write(f"{int(time.time()) - 25 * 3600}\n")
        if "stale" in hold or "stale_only" in hold:
            e["ROSSINI_SSH_STOP_CMD"] = f"echo stopped >> '{self.tmp}/ssh-stopped'"
            t = time.time() - 25 * 3600
            os.utime(f"{self.tmp}/stay-on", (t, t))
        self.p = subprocess.Popen([World.host, app], env=e, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.t0 = self.touched = time.monotonic()
        self.since = "it opened"
        self.out, self.cs = open(self.fifo, "w"), 99990000000
        self.need(" start (pid ", 8)
        time.sleep(1.0)

    # -- reaching a state
    def need(self, s, secs=5, n=1, what=None):
        """the log has S (N times) within SECS, or the cell wasn't set up"""
        t = time.monotonic()
        while self.logtext().count(s) < n:
            if time.monotonic() - t > secs: raise Setup(what or f"no \"{s}\" in the log")
            time.sleep(0.05)

    def sound(self, s, secs=5):
        """the stand-in sound program was sent the line S"""
        t = time.monotonic()
        while not any(l.split(" ")[0] == s for l in self.helper().splitlines()):
            if time.monotonic() - t > secs: raise Setup(f"the sound program wasn't sent \"{s}\"")
            time.sleep(0.05)

    def helper(self):
        try: return open(self.hlog, errors="replace").read()
        except OSError: return ""

    def tap(self, x, y, wait=0.6):
        self.touched = time.monotonic()   # (when the program was sent it: what its idle clocks count from)
        Slate.tap(self, x, y, wait)

    def power(self, wait=0.9):   # (a press of the power button)
        self.touched = time.monotonic()
        self._line("powerkey 1 0 0 0"); time.sleep(wait)

    def mark(self, since, at=None):
        """the limit counts from now (AT: from then, e.g. self.touched, the last tap)"""
        self.t0, self.since, self.n0, self.l0 = at or time.monotonic(), since, self.asks(), len(self.sleep_lines())

    def after(self, line, since, secs=8):
        """… from when LINE comes into the log (a sleep asked on that very line counts: 0 s)"""
        n, l = self.asks(), len(self.sleep_lines())
        self.need(line, secs)
        self.t0, self.since, self.n0, self.l0 = time.monotonic(), since, n, l

    # -- what happened
    n0 = l0 = 0
    def asks(self):   # how often the program ran its sleep command (player_sleep_kindle, lockscreen.c)
        try: return open(self.slept).read().count("slept")
        except OSError: return 0

    def sleep_lines(self):   # the log's lines that say a sleep was asked, and why
        return [x[20:] for x in self.logtext().splitlines() if x.endswith(": the Kindle sleeps") or x.endswith("back to sleep")]

    def why(self):   # … the first since the mark
        l = self.sleep_lines()
        return l[self.l0] if len(l) > self.l0 else "no line in the log says why"

    def asked_by(self, secs):
        """seconds from the mark to the first sleep asked, None if none by SECS after the mark"""
        while True:
            if self.asks() > self.n0: return max(0.0, time.monotonic() - self.t0)
            if time.monotonic() - self.t0 > secs: return None
            if self.p.poll() is not None: raise Setup(f"the program ended (exit {self.p.returncode})")
            time.sleep(0.1)

    def sleeps(self, limit=LIMIT, soonest=None):
        """(ok, what): asked to sleep within LIMIT + MARGIN of the mark, and not before SOONEST (default LIMIT - 1)"""
        soonest = limit - 1 if soonest is None else soonest
        t = self.asked_by(limit + MARGIN)
        if t is None:
            said = self.sleep_lines()[self.l0:]   # (a line with no command run: said, not asked)
            return False, f"still awake {limit + MARGIN} s after {self.since}" + (f" (the log says \"{said[0]}\", but no sleep was asked)" if said else "")
        time.sleep(0.3)   # (the line may come just after the command)
        if t < soonest: return False, f"asked to sleep only {t:.1f} s after {self.since} ({self.why()})"
        return True, f"{t:.1f} s: {self.why()}"

    def awake(self, secs=LIMIT + MARGIN, still=None):
        """(ok, what): no sleep asked for SECS after the mark (STILL: and the hold is still on then, or the cell is void)"""
        t = self.asked_by(secs)
        if t is not None:
            time.sleep(0.3)
            return False, f"asked to sleep {t:.1f} s after {self.since} ({self.why()})"
        if still:
            bad = still()
            if bad: raise Setup(bad)
        return True, f"awake {secs} s"


# ---- where the taps go (design units, 758 x 1024; found on tools/shots-rossini.sh's pictures)
POD_PLAY = (619, 286)        # Podcasts › Episodes: the first episode's ▶ (it opens the player, playing)
AB_PILL = (368, 44)          # Audiobooks: the header's pill, its cover (the player, cued)
PLAYER_PLAY = (379, 793)     # the player's ⏯ (Podcasts, Audiobooks)
PLAYER_MOON = (692, 923)     # … its sleep timer
TIMER_EOC = (542, 760)       # … the card's "End of chapter"
DOZE_PLAY = (379, 46)        # every sleep screen's ⏯
BOOK_SMALL = (100, 210)      # Read Along: the first book (Zero Fathoms: a page)
BOOK_LONG = (100, 884)       # … The Lantern Keeper (chapters)
SHEET_READ, SHEET_BOTH, SHEET_LISTEN = (117, 962), (291, 962), (466, 962)   # a book's sheet: Read, Read and Listen, Listen
LISTEN_PLAY = (379, 836)     # Listen's player: ⏯
PAGE_PAUSE = (608, 978)      # Read and Listen, on the page: Pause
STORY_LISTEN = (198, 946)    # Storytime, a story's page: Listen
PN_WHITE = (117, 148)        # Pink Noise: the first sound (into the mix, playing)
PN_PLAY = (379, 910)         # … its ⏯
STORY = "storytime:story:st03"


def pod_playing(w):
    w.tap(*POD_PLAY); w.need("open audiobook"); w.need("audiobooks: playing"); w.sound("go")
def ab_playing(w):
    w.tap(*AB_PILL); w.need("open audiobook"); w.tap(*PLAYER_PLAY); w.need("audiobooks: playing"); w.sound("go")
def ab_still(w): return lambda: "the player ended" if w.logged("audiobooks: the player ended") or w.logged("audiobooks: the end of") else None
def listen_playing(w, book=BOOK_LONG, sheet=SHEET_LISTEN):
    w.tap(*book); w.need("open book_sheet"); w.tap(*sheet); w.need("listen: from chapter"); w.need("listen: the voice is ready")
def story_playing(w):
    w.tap(*STORY_LISTEN); w.need("storytime: listen to"); w.need("listen: from chapter"); w.need("listen: the voice is ready")
def listen_still(w): return lambda: "the voice stopped" if w.logged("listen: stopped") or w.logged("listen: the end of the book") else None
def pn_playing(w):
    w.tap(*PN_WHITE); w.need("pinknoise: playing"); w.sound("play")
def pn_still(w): return lambda: "the sound stopped" if w.logged("pinknoise: paused") or w.logged("rossini-noise ended") else None


# -- the shared player (Podcasts, Audiobooks): START puts it in the player, playing
def c_playing(start, still=ab_still):
    def run(w): start(w); w.mark("it started playing"); return w.awake(still=still(w))
    return run
def c_paused(start):
    def run(w): start(w); w.tap(*PLAYER_PLAY); w.sound("pause"); w.mark("the pause", w.touched); return w.sleeps()
    return run
def c_doze_playing(start, screen="open podcast_sleep", still=ab_still):
    def run(w): start(w); w.power(); w.need(screen); w.mark("its sleep screen came up"); return w.awake(still=still(w))
    return run
def c_doze_paused(start, screen="open podcast_sleep"):
    def run(w): start(w); w.power(); w.need(screen); w.tap(*DOZE_PLAY); w.sound("pause"); w.mark("the pause", w.touched); return w.sleeps()
    return run
def c_ended(start, line):   # (IDLE_TEST_END_S: the stand-in says `end` 3 s into playing)
    def run(w): start(w); w.after(line, "the end"); return w.sleeps(soonest=0)
    return run
def c_doze_ended(start, line):
    def run(w): start(w); w.power(0.3); w.need("open podcast_sleep"); w.after(line, "the end"); return w.sleeps(soonest=0)
    return run
def c_ab_timer(w):   # Audiobooks' sleep timer, End of chapter: the stand-in's next `file` 3 s into playing
    ab_playing(w); w.tap(*PLAYER_MOON); w.need("open audiobook_sleep"); w.tap(*TIMER_EOC); w.need("sleep timer End of chapter")
    w.after("audiobooks: sleep timer: the end of the chapter", "the timer's end", 10); return w.sleeps(soonest=0)
def c_ab_doze_chapter(w):   # Audiobooks' sleep screen plays to the chapter's end, then the Kindle sleeps
    ab_playing(w); w.power(0.3); w.need("open podcast_sleep")
    w.after("the sleep screen: the end of the chapter", "the chapter's end"); return w.sleeps(soonest=0)

# -- Auto Sleep (step 4): playing untouched for the limit, the player's sleep screen by itself; never a real sleep
def c_auto_doze(start, screen, still):
    def run(w):
        start(w); w.mark("it started playing", w.touched)
        w.need(f"open {screen}", LIMIT + MARGIN, what=f"no {screen} within {LIMIT + MARGIN} s untouched")
        if not w.logged("the player's sleep screen (Auto Sleep)"): return False, "its sleep screen came, but not by Auto Sleep"
        return w.awake(still=still(w))
    return run
def c_auto_then_pause(start, screen):   # … then paused under it (its ⏯): asleep in the limit, the sleep screen closed first
    def run(w):
        start(w); w.need(f"open {screen}", LIMIT + MARGIN); w.tap(*DOZE_PLAY); w.sound("pause")
        w.mark("the pause", w.touched); return w.sleeps()
    return run
def c_auto_off(start, screen, still):
    def run(w):
        start(w); w.mark("it started playing", w.touched); ok, what = w.awake(still=still(w))
        if w.logged(f"open {screen}"): return False, "Auto Sleep is off, but its sleep screen came"
        return ok, what
    return run

# -- Read Along's Listen (and Storytime's, which is the same player)
def c_listen_paused(start):
    def run(w): start(w); w.need("open player"); w.tap(*LISTEN_PLAY); w.sound("pause"); w.mark("the pause", w.touched); return w.sleeps()
    return run
def c_listen_doze_playing(start):
    def run(w): start(w); w.need("open player"); w.power(); w.need("open listen_sleep"); w.mark("its sleep screen came up"); return w.awake(still=listen_still(w))
    return run
def c_listen_doze_paused(start):
    def run(w):
        start(w); w.need("open player"); w.power(); w.need("open listen_sleep"); w.tap(*DOZE_PLAY); w.sound("pause")
        w.mark("the pause", w.touched); return w.sleeps()
    return run
def c_listen_ended(start):
    def run(w): start(w); w.after("listen: the end of the book", "the end", 12); return w.sleeps(soonest=0)
    return run
def c_page_paused(w):
    listen_playing(w, sheet=SHEET_BOTH); w.tap(*PAGE_PAUSE); w.sound("pause"); w.mark("the pause", w.touched); return w.sleeps()

# -- Pink Noise
def c_pn_paused(w): pn_playing(w); w.tap(*PN_PLAY); w.need("pinknoise: paused"); w.mark("the pause", w.touched); return w.sleeps()
def c_pn_doze_paused(w):
    pn_playing(w); w.power(); w.need("open pn_doze"); w.tap(*DOZE_PLAY); w.need("pinknoise: paused"); w.mark("the pause", w.touched); return w.sleeps()
def c_pn_timer(doze):   # its sleep timer, 1 min (the shots' KAPPS_PN_TIMER: set as the app opens, 59 s left), run out
    def run(w):
        pn_playing(w)
        if doze: w.power(); w.need("open pn_doze")
        w.after("pinknoise: sleep timer: over", "the timer's end", 75); return w.sleeps(soonest=0)
    return run

# -- the holds
def c_job(w):   # Read Along, a book open, Save for offline running (KAPPS_READER_AUTO=save; the stand-in voice's IDLE_TEST_SAVE_S a piece)
    w.tap(*BOOK_SMALL); w.need("open book_sheet"); w.tap(*SHEET_READ); w.need("listen: offline: saving the book")
    w.mark("the job started")
    t = w.asked_by(LIMIT + 3)   # (it runs ~12 s)
    if t is not None: return False, f"asked to sleep {t:.1f} s into the job ({w.why()})"
    if w.logged("the book is saved"): raise Setup("the job ended too soon to tell")
    w.need("listen: offline: the book is saved", 15); w.mark("the job ended")
    return w.sleeps()
def c_lock(w):   # asleep (power 1: the lock armed), a wake (power 0), never unlocked
    w._line("power 1 0 0 0"); w.need("lock: armed"); time.sleep(0.5)
    t = time.monotonic()
    w._line("power 0 0 0 0"); w.need("power 0: awake"); w.mark("the wake", t)
    return w.sleeps(limit=LOCK_S)
def c_menu(w):   # the power button's shortcuts (Button: shortcuts), left open
    w.power(); w.need("power button: the menu"); w.mark("the press", w.touched); return w.sleeps()
def c_app_awake(w): return w.awake()   # (from when it opened)
def c_stay_stale(w):
    w.need("Stay on switched off by itself", 8)
    if os.path.exists(f"{w.tmp}/stay-on"): return False, "the log says so, but stay-on is still there"
    time.sleep(0.5)
    if not os.path.exists(f"{w.tmp}/ssh-stopped"): return False, "Stay on went, but SSH wasn't stopped"
    return w.sleeps()
JOB_APPS = {"webconfig": "its page serves the phone; capped at 30 min untouched"}   # (apps whose screen is a job: a keep_awake each tick)
def c_paused_awake(start):
    def run(w): start(w); w.tap(*PLAYER_PLAY); w.sound("pause"); w.mark("the pause", w.touched); return w.awake()
    return run


def app_ids(host):
    """what the program itself says opens: its usage line's ids (rapp_list: every row of APPS_ with a screen) and the deep
    links that need no id"""
    # (KAPPS_DIR: the Python apps are the folders it finds there, no rows of the program's: 2026-11-29)
    u = subprocess.run([host, "no-such-app"], capture_output=True, text=True, env=dict(os.environ, KAPPS_DIR=__import__("drive").kapps_dir(ROOT))).stderr
    m = re.search(r"^usage: \S+ (\S+)$", u, re.M)
    if not m: sys.exit(f"idle-sleep-test: no usage line from {host}:\n{u}")
    ids = m.group(1).split("|")
    d = re.search(r"^deep links: (.*)$", u, re.M)
    for part in (d.group(1).split(", ") if d else []):
        pre, _, alts = part.partition(":") if ":" in part else ("", "", part)
        for a in alts.split("|"):
            name = f"{pre}:{a}" if pre else a
            if not re.search(r"[A-Z\[]", name) and name not in ids: ids.append(name)
    return ids


class Cell:
    def __init__(self, name, app, mode, run, env=None, conf=None, hold=(), first=False):
        self.name, self.app, self.mode, self.run, self.env, self.conf, self.hold, self.first = name, app, mode, run, env, conf, hold, first
        self.needs = [{"ssh": "ROSSINI_SSH_PID", "stay": "ROSSINI_STAY_FILE", "login": "ROSSINI_STAY_FILE",
                       "stale": "ROSSINI_STAY_FILE", "nolog": "ROSSINI_STAY_FILE",
                       "stale_only": "ROSSINI_STAY_FILE"}[h] for h in hold]


def cells(host):
    """every cell, for each Button mode"""
    out = []
    for mode in MODES:
        def add(what, app, run, env=None, mode=mode, **k): out.append(Cell(f"{mode:<9} {what}", app, mode, run, env, **k))
        for a in app_ids(host):
            if a in JOB_APPS: add(f"app {a}: a job, awake ({JOB_APPS[a]})", a, c_app_awake); continue
            add(f"app {a}", a, lambda w: (w.need("open "), w.sleeps())[1])
        add("app webconfig, a job capped at 8 s: asleep after its cap", "webconfig", lambda w: (w.need("open "), w.sleeps(limit=8, soonest=7))[1],
            {"ROSSINI_JOB_CAP_S": "8"})
        if mode == "shortcuts": add("the power button's shortcuts left open", "todo", c_menu)
        END, NEXT, FAST = {"IDLE_TEST_END_S": "4"}, {"IDLE_TEST_NEXT_S": "5"}, {"IDLE_TEST_WORD_S": "0.01"}
        for name, app, start in (("Podcasts", "podcasts", pod_playing), ("Audiobooks", "audiobooks", ab_playing)):
            add(f"{name}: playing", app, c_playing(start))
            add(f"{name}: paused", app, c_paused(start))
            add(f"{name}: its sleep screen up, playing", app, c_doze_playing(start))
            add(f"{name}: its sleep screen up, paused", app, c_doze_paused(start))
        add("Podcasts: the episode ended", "podcasts", c_ended(pod_playing, "podcasts: finished"), END)
        add("Podcasts: its sleep screen up, the episode ended", "podcasts", c_doze_ended(pod_playing, "podcasts: finished"), END)
        add("Audiobooks: the book ended", "audiobooks", c_ended(ab_playing, "audiobooks: the end of"), END)
        add("Audiobooks: its sleep screen up, the book ended", "audiobooks", c_doze_ended(ab_playing, "audiobooks: the end of"), END)
        add("Audiobooks: the sleep timer (End of chapter) run out", "audiobooks", c_ab_timer, NEXT)
        add("Audiobooks: its sleep screen up, the chapter ended", "audiobooks", c_ab_doze_chapter, NEXT)
        for name, app, start in (("Read Along's Listen", "reader", listen_playing), ("Storytime", STORY, story_playing)):
            add(f"{name}: playing", app, c_playing(lambda w, s=start: (s(w), w.need("open player")), still=listen_still))
            add(f"{name}: paused", app, c_listen_paused(start))
            add(f"{name}: its sleep screen up, playing", app, c_listen_doze_playing(start))
            add(f"{name}: its sleep screen up, paused", app, c_listen_doze_paused(start))
        add("Read Along's Listen: the book ended", "reader", c_listen_ended(lambda w: listen_playing(w, BOOK_SMALL)), FAST)
        add("Storytime: the story ended", STORY, c_listen_ended(story_playing), FAST)
        add("Read Along on the page: playing", "reader", c_playing(lambda w: listen_playing(w, sheet=SHEET_BOTH), still=listen_still))
        add("Read Along on the page: paused", "reader", c_page_paused)
        add("Read Along on the page: the book ended", "reader", c_listen_ended(lambda w: listen_playing(w, BOOK_SMALL, SHEET_BOTH)), FAST)
        add("Pink Noise: playing", "pinknoise", c_playing(pn_playing, still=pn_still))
        add("Pink Noise: paused", "pinknoise", c_pn_paused)
        add("Pink Noise: its sleep screen up, playing", "pinknoise", c_doze_playing(pn_playing, "open pn_doze", pn_still))
        add("Pink Noise: its sleep screen up, paused", "pinknoise", c_pn_doze_paused)
        TIMER = {"KAPPS_PREVIEW": "1", "KAPPS_PN_TIMER": "1"}   # (a minute: these cells start first, the run waits for them)
        add("Pink Noise: the sleep timer (1 min) run out", "pinknoise", c_pn_timer(0), TIMER, first=True)
        add("Pink Noise: its sleep screen up, the sleep timer (1 min) run out", "pinknoise", c_pn_timer(1), TIMER, first=True)
        # Auto Sleep (on by default; config/power.conf listen_doze=0: off)
        OFF = {"power.conf": "listen_doze=0\n"}
        add("Podcasts: playing untouched: its sleep screen by itself (Auto Sleep)", "podcasts", c_auto_doze(pod_playing, "podcast_sleep", ab_still))
        add("Podcasts: … then paused under it: asleep", "podcasts", c_auto_then_pause(pod_playing, "podcast_sleep"))
        add("Podcasts: Auto Sleep off: playing untouched, no sleep screen", "podcasts", c_auto_off(pod_playing, "podcast_sleep", ab_still), conf=OFF)
        add("Read Along's Listen: playing untouched: its sleep screen by itself", "reader",
            c_auto_doze(lambda w: (listen_playing(w), w.need("open player")), "listen_sleep", listen_still))
        add("Pink Noise: playing untouched: its sleep screen by itself", "pinknoise", c_auto_doze(pn_playing, "pn_doze", pn_still))
        # the holds
        add("a job (Read Along saving a book): awake while it runs, asleep after", "reader", c_job,
            {"KAPPS_READER_AUTO": "save", "IDLE_TEST_SAVE_S": "1.5"})
        add(f"the lock, not unlocked: asleep again in its own {LOCK_S} s", "apps", c_lock, conf={"startup.conf": "start=apps\n"})
        add("SSH running, To-do open: awake", "todo", c_app_awake, hold=("ssh",))
        add("SSH running, Podcasts paused: awake", "podcasts", c_paused_awake(pod_playing), hold=("ssh",))
        add("Stay on (SSH not running), To-do open: asleep within the limit", "todo", lambda w: w.sleeps(), hold=("stay",))
        add("Stay on (SSH not running), Podcasts paused: asleep within the limit", "podcasts", c_paused(pod_playing), hold=("stay",))
        add("Stay on (SSH not running), Podcasts paused on its sleep screen: asleep within the limit", "podcasts",
            c_doze_paused(pod_playing), hold=("stay",))
        add("Stay on and SSH running, no login in 30 min, To-do open: asleep within the limit", "todo", lambda w: w.sleeps(), hold=("ssh", "stay"))
        add("Stay on and SSH running, no login in 30 min, Podcasts paused: asleep", "podcasts", c_paused(pod_playing), hold=("ssh", "stay"))
        add("Stay on and SSH running, a login a minute ago, To-do open: awake", "todo", c_app_awake, hold=("ssh", "stay", "login"))
        add("Stay on set 25 h ago, no login: switched off by itself, asleep", "todo", c_stay_stale, hold=("ssh", "stay", "stale"))
        add("Stay on set 25 h ago, no record of logins yet: kept (the 24 h count from now), SSH holds", "todo", c_app_awake,
            hold=("ssh", "stay", "stale_only", "nolog"))
    return out


def gap_of(name):
    for rx, why in KNOWN_GAPS:
        if re.search(rx, name): return why
    return None


def run_cell(c, program, keep=False, verbose=False):
    missing = [v for v in c.needs if v.encode() not in program]
    if missing:   # (the program has no way to fake this hold yet)
        return f"gap  {c.name}: not run, needs a hook ({', '.join(missing)})   [{'; '.join(HOOKS[v] for v in missing)}]"
    w, tail = None, ""
    try:
        w = World(c.app, c.mode, c.env, c.conf, c.hold)
        ok, what = c.run(w)
    except Setup as e:
        ok, what = None, f"not set up: {e}"
    except Exception as e:   # (a cell's own error is that cell's FAIL, not the run's)
        ok, what = None, f"{type(e).__name__}: {e}"
    finally:
        if w:
            if verbose or ok is None: tail = "\n".join("       | " + l for l in w.logtext().splitlines()[-12:])
            try: w.out.close()
            except OSError: pass
            w.p.terminate()
            try: w.p.wait(5)
            except subprocess.TimeoutExpired: w.p.kill()
            if keep: tail += f"\n       | kept: {w.tmp}"
            else: shutil.rmtree(w.tmp, ignore_errors=True)
    gap = gap_of(c.name)
    if ok is None: line = f"FAIL {c.name}: {what}"
    elif ok and gap: line = f"FAIL {c.name}: it passes now ({what}): take it out of KNOWN_GAPS (\"{gap}\")"
    elif ok: line = f"ok   {c.name}" + (f"   ({what})" if verbose else "")
    elif gap: line = f"gap  {c.name}: {what}   [{gap}]"
    else: line = f"FAIL {c.name}: {what}"
    return line + (("\n" + tail) if tail and (verbose or ok is None) else "")


def main(a):
    host, only, jobs, keep, verbose, listing = None, None, 0, False, False, False
    while a:
        x = a.pop(0)
        if x == "--only": only = a.pop(0)
        elif x == "--jobs": jobs = int(a.pop(0))
        elif x == "--keep": keep = True
        elif x == "-v": verbose = True
        elif x == "--list": listing = True
        elif x.startswith("-"): sys.exit(__doc__)
        else: host = x
    host = host or os.environ.get("ROSSINI_HOST") or f"{ROOT}/.build/rossini/rossini-host"
    if not os.access(host, os.X_OK): sys.exit(f"idle-sleep-test: no {host}: tools/build-rossini.sh --host BUILD_DIR")
    t0 = time.monotonic()
    todo = [c for c in cells(host) if not only or re.search(only, c.name)]
    if listing:
        for c in todo: print(c.name + (f"   [gap: {gap_of(c.name)}]" if gap_of(c.name) else "") + (f"   [needs {', '.join(c.needs)}]" if c.needs else ""))
        for what, var, why in NEEDS_HOOK: print(f"(not written: needs {var}) {what}")
        return 0
    program = open(host, "rb").read()
    World.host = host
    World.base = tempfile.mkdtemp(prefix="idle-")
    World.kd = f"{World.base}/kd"   # KAPPS_DIR: the app's folder as it is, but bin/: the stand-in sound
    os.makedirs(f"{World.kd}/bin")
    from drive import make_kapps_dir
    make_kapps_dir(World.kd, ROOT)
    for n in ("rossini-play", "rossini-noise", "rossini-tts"):
        open(f"{World.kd}/bin/{n}", "w").write(f"#!{sys.executable} -I\n{STANDIN}")
        os.chmod(f"{World.kd}/bin/{n}", 0o755)
    lines = []
    try:
        with ThreadPoolExecutor(max_workers=jobs or min(48, 6 * (os.cpu_count() or 4))) as ex:
            started = {}   # (the minute-long cells first; printed in the table's order, each as soon as those before it are done)
            for c in sorted(todo, key=lambda c: not c.first): started[c.name] = ex.submit(run_cell, c, program, keep, verbose)
            for c in todo:
                line = started[c.name].result()
                print(line, flush=True); lines.append(line)
    finally:
        if not keep: shutil.rmtree(World.base, ignore_errors=True)
    if not only:
        for what, var, why in NEEDS_HOOK:
            if var.encode() in program: line = f"FAIL {what}: {var} is in the program now: write this cell and take it out of NEEDS_HOOK"
            else: line = f"gap  {what}: not run, needs a hook ({var})   [{why}]"
            print(line); lines.append(line)
    n = {k: sum(1 for l in lines if l.startswith(k)) for k in ("ok", "gap", "FAIL")}
    print(f"{n['ok']} ok, {n['gap']} gaps, {n['FAIL']} FAILED in {time.monotonic() - t0:.0f} s"
          + ("" if n["FAIL"] else ": all as expected"))
    return 1 if n["FAIL"] else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
