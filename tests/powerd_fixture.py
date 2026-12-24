#!/usr/bin/env python3
"""
tests/powerd_fixture.py — the real power daemon for a test: cyberslate-powerd-host started over stand-in devices
(Powerd), with the small helpers its tests share (check, ok, wfile, rfile, pack_key, release_suspend). The daemon is
the one beside the cyberslate-host a test was given (tools/check.sh passes BUILD_DIR/cyberslate-host as argv[1]).

    from powerd_fixture import Powerd, check, ok
    d = Powerd(extra_env={"CYBERSLATE_POWERD_STANDBY_SLEEP_MS": "60000"})
    d.cmd("status"); d.send_key(1); d.send_key(0); d.wait_event("standby"); d.close()
A shell is pointed at it with CYBERSLATE_POWERD_SOCK=d.sock_path (drive.Slate(powerd="real") does both).
"""
import os, select, shutil, socket, struct, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# check.sh passes BUILD_DIR/cyberslate-host as argv[1]; locate sibling cyberslate-powerd-host
if len(sys.argv) > 1 and os.path.basename(sys.argv[1]).startswith("cyberslate-host"):
    POWERD = os.path.join(os.path.dirname(os.path.abspath(sys.argv[1])), "cyberslate-powerd-host")
elif len(sys.argv) > 1:
    POWERD = sys.argv[1]
else:
    POWERD = os.path.join(ROOT, ".build/cyberslate/cyberslate-powerd-host")

EV_KEY, KEY_POWER = 0x01, 116
ok = []


def check(name, cond, detail=""):
    ok.append(bool(cond))
    print(("ok   " if cond else "FAIL ") + name + ("" if cond or not detail else f"   [{detail}]"))


def wfile(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)


def rfile(path):
    try:
        return open(path).read().strip()
    except OSError:
        return ""


def pack_key(val, t_ms=1000):
    sec, usec = divmod(t_ms, 1000)
    return struct.pack("<IIHHi", sec, usec * 1000, EV_KEY, KEY_POWER, val)


class Powerd:
    """cyberslate-powerd-host itself, over stand-ins for what it drives: a key device and a uevent pipe (fifos), the
    light, the battery, the charger, the cover, the RTC and /sys/power/state (files in a folder of its own)."""
    def __init__(self, extra_env=None, init_fl="170\n"):
        self.tmp = tempfile.mkdtemp(prefix="powerd-test-")
        self.sock_path = os.path.join(self.tmp, "powerd.sock")
        self.key_fifo = os.path.join(self.tmp, "pwrkey.ev")
        self.uev_fifo = os.path.join(self.tmp, "uevents.pipe")
        os.mkfifo(self.key_fifo)
        os.mkfifo(self.uev_fifo)

        self.fl_file = os.path.join(self.tmp, "fl_brightness")
        self.bat_dir = os.path.join(self.tmp, "bat")
        self.ac_file = os.path.join(self.tmp, "ac_online")
        self.hall_file = os.path.join(self.tmp, "hall_detect")
        self.rtc_dir = os.path.join(self.tmp, "rtc0")
        self.state_file = os.path.join(self.tmp, "power_state")
        self.cover_conf = os.path.join(self.tmp, "startup.conf")
        self.hooks_log = os.path.join(self.tmp, "hooks.log")
        self.startup_sh = os.path.join(self.tmp, "kobo-startup.sh")
        self.stderr_log = os.path.join(self.tmp, "stderr.log")

        wfile(self.fl_file, init_fl)  # default level 12
        wfile(os.path.join(self.bat_dir, "capacity"), "85\n")
        wfile(os.path.join(self.bat_dir, "voltage_now"), "3920000\n")
        wfile(os.path.join(self.bat_dir, "current_now"), "-45000\n")
        wfile(os.path.join(self.bat_dir, "status"), "Discharging\n")
        wfile(self.ac_file, "0\n")
        wfile(self.hall_file, "0\n")
        os.makedirs(self.rtc_dir, exist_ok=True)
        wfile(os.path.join(self.rtc_dir, "wakealarm"), "0\n")
        wfile(self.cover_conf, "cover=on\n")

        env = dict(
            os.environ,
            CYBERSLATE_POWERD_SOCK=self.sock_path,
            CYBERSLATE_POWERD_PWRKEY=self.key_fifo,
            CYBERSLATE_POWERD_UEVENT_PIPE=self.uev_fifo,
            CYBERSLATE_POWERD_FL_SYSFS=self.fl_file,
            CYBERSLATE_POWERD_BAT_DIR=self.bat_dir,
            CYBERSLATE_POWERD_AC_ONLINE=self.ac_file,
            CYBERSLATE_POWERD_HALL_FILE=self.hall_file,
            CYBERSLATE_POWERD_RTC_DIR=self.rtc_dir,
            CYBERSLATE_POWERD_POWER_STATE=self.state_file,
            CYBERSLATE_POWERD_COVER_CONF=self.cover_conf,
            CYBERSLATE_POWERD_SLEEP_HOOK=f"echo sleep-hook >> {self.hooks_log}",
            CYBERSLATE_POWERD_CRIT_HOOK=f"echo crit-hook >> {self.hooks_log}",
            CYBERSLATE_POWERD_POWEROFF_CMD=f"echo poweroff >> {self.hooks_log}",
            CYBERSLATE_POWERD_REBOOT_CMD=f"echo reboot >> {self.hooks_log}",
            CYBERSLATE_STARTUP_SH=self.startup_sh,   # (no script there: `poweroff` and `reboot` run the two above)
            CYBERSLATE_POWERD_POLL_MS="120",
            CYBERSLATE_POWERD_HOLD_MS="280",
            CYBERSLATE_POWERD_SUSPEND_DELAY_MS="220",
            CYBERSLATE_POWERD_RTS_GRACE_MS="80",
            CYBERSLATE_POWERD_WAKE_PRESS_MS="400",   # (how long a resume waits for the power button's press)
            CYBERSLATE_POWERD_NO_NETLINK="1",
            CYBERSLATE_POWERD_FADE_MS="0",   # (the light at once, so that a level can be read right after its event; 13 fades)
        )
        if extra_env:
            env.update(extra_env)

        self._err = open(self.stderr_log, "w")
        self.env = env
        self._start()
        self.events = []
        self.key_w = os.open(self.key_fifo, os.O_WRONLY)
        self.uev_w = os.open(self.uev_fifo, os.O_WRONLY)

    def _start(self):
        self.p = subprocess.Popen([POWERD], env=self.env, stdout=subprocess.DEVNULL, stderr=self._err)
        for _ in range(50):
            if os.path.exists(self.sock_path):
                break
            time.sleep(0.05)
        self.sub = self._connect()
        assert self.cmd_on(self.sub, "subscribe") == "ok subscribed"

    def restart(self):
        """The daemon stopped and started again over the same stand-ins, as an update or a crash does under a live shell"""
        try:
            self.cmd("quit")
        except Exception:
            pass
        try:
            self.sub.close()
        except OSError:
            pass
        try:
            self.p.wait(timeout=3.0)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()
        try:
            os.unlink(self.sock_path)
        except OSError:
            pass
        self._start()

    def _connect(self):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(self.sock_path)
        s.settimeout(2.0)
        return s

    def cmd_on(self, s, line):
        s.sendall((line + "\n").encode())
        buf = b""
        while b"\n" not in buf:
            ch = s.recv(4096)
            if not ch:
                break
            buf += ch
        return buf.decode(errors="replace").strip()

    def cmd(self, line):
        s = self._connect()
        try:
            return self.cmd_on(s, line)
        finally:
            s.close()

    def drain_events(self, wait_s=0.15):
        end = time.time() + wait_s
        while True:
            rem = max(0.0, end - time.time())
            r, _, _ = select.select([self.sub], [], [], rem)
            if not r:
                break
            chunk = self.sub.recv(4096).decode(errors="replace")
            if not chunk:
                break
            for ln in chunk.splitlines():
                if ln.startswith("event "):
                    self.events.append(ln[6:])

    def wait_event(self, prefix, secs=2.5, start=0):
        end = time.time() + secs
        while time.time() < end:
            self.drain_events(0.05)
            for ev in self.events[start:]:
                if ev == prefix or ev.startswith(prefix + " "):
                    return ev
        return None

    def send_key(self, val):
        os.write(self.key_w, pack_key(val))

    def send_uevent(self, line):
        os.write(self.uev_w, (line + "\n").encode())

    def close(self):
        try:
            self.cmd("quit")
        except Exception:
            pass
        for fd in (self.key_w, self.uev_w):
            try:
                os.close(fd)
            except OSError:
                pass
        try:
            self.sub.close()
        except OSError:
            pass
        try:
            self.p.wait(timeout=3.0)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()
        self._err.close()
        shutil.rmtree(self.tmp, ignore_errors=True)


def release_suspend(d, wait=1.5):
    """With the power state a FIFO, the daemon's write waits like a real suspend until this reads it."""
    fd = os.open(d.state_file, os.O_RDONLY | os.O_NONBLOCK)
    end, data = time.time() + wait, b""
    while time.time() < end and not data:
        try:
            data = os.read(fd, 16)
        except BlockingIOError:
            pass
        time.sleep(0.02)
    os.close(fd)
    return data.decode().strip()
