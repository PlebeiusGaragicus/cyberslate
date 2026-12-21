"""
zygote.py — Warm Python process (`cyberslate pyapp-zygote`).

Preloads core SDK and stdlib modules, prints "ready" on its datagram socket (fd 0),
and forks on each {"id", "dir", "uid"} request with transferred stdio/log/namespace fds.
On the device, each child joins its mount namespace and permanently drops root before
importing app code.
"""
import os
import signal
import socket
import sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
import slate   # noqa: E402  (and what the apps import: loaded once, shared by every fork)
import json, math, random, re, struct, time, traceback, datetime, textwrap, select, typing   # noqa: E401,E402,F401
import run   # noqa: E402
import kit, agentkit   # noqa: E401,E402,F401  (preloaded & byte-compiled while writable)
# Optional SDK modules and core pyapps/: byte-compile stale/missing .pyc while root (both are mounted read-only inside
# app namespaces), never preload into sys.modules so app-local modules with the same name are not shadowed.
if not sys.dont_write_bytecode:
    _tag = sys.implementation.cache_tag
    _pre = {"zygote.py", "slate.py", "run.py", "kit.py", "agentkit.py"}
    _stale = []
    _dirs = [here]
    _pyapps = os.path.join(os.path.dirname(here), "pyapps")
    if os.path.isdir(_pyapps) and os.access(_pyapps, os.W_OK):
        for _ad in os.listdir(_pyapps):
            if _ad.endswith(".good"):
                continue
            _p = os.path.join(_pyapps, _ad)
            if os.path.isdir(_p):
                _dirs.append(_p)
    for _d in _dirs:
        if not os.access(_d, os.W_OK):
            continue
        _skip = _pre if _d == here else ()
        try:
            _fns = os.listdir(_d)
        except OSError:
            continue
        for _fn in _fns:
            if not _fn.endswith(".py") or _fn in _skip:
                continue
            _src = os.path.join(_d, _fn)
            _pyc = os.path.join(_d, "__pycache__", "%s.%s.pyc" % (_fn[:-3], _tag)) if _tag else ""
            try:
                if not _pyc or os.stat(_pyc).st_mtime < os.stat(_src).st_mtime:
                    _stale.append(_src)
            except OSError:
                _stale.append(_src)
    if _stale:
        import py_compile   # noqa: E402
        for _src in _stale:
            try: py_compile.compile(_src, doraise=False, quiet=2)
            except Exception: pass   # noqa: E722


kids = []   # (the apps forked, alive or not: pruned at each fork)


def on_hup(signum, frame):
    """The system gone (PR_SET_PDEATHSIG): its apps end with it (one stuck in a loop would never read its pipe's EOF)."""
    for p in kids:
        try: os.kill(p, signal.SIGTERM)
        except OSError: pass
    os._exit(0)


def main():
    sock = socket.socket(fileno=0)
    signal.signal(signal.SIGCHLD, signal.SIG_IGN)   # (the apps it forks: reaped by the kernel as they end)
    signal.signal(signal.SIGHUP, on_hup)
    slate.log("the warm Python: ready")
    sock.send(b"ready")
    # On non-Linux (no PR_SET_PDEATHSIG), poll parent PID every 2 s so host test runs never leak orphan zygotes.
    parent, look = os.getppid(), None if sys.platform.startswith("linux") else 2.0
    while True:
        while look and not select.select([sock], [], [], look)[0]:
            if os.getppid() != parent or parent == 1: on_hup(0, None)   # (1: it was gone before we got this far)
        try:
            msg, fds, _, _ = socket.recv_fds(sock, 4096, 4)
        except OSError as e:
            slate.log("the warm Python: its socket:", e)
            return 1
        if not msg: return 0   # (the system closed it)
        try:
            req = json.loads(msg)
            app_id, d = req["id"], req["dir"]
        except (ValueError, KeyError):
            slate.log("the warm Python: a bad request:", msg[:200])
            for f in fds: os.close(f)
            continue
        uid = req.get("uid", 0)
        if len(fds) != (4 if uid else 3) or not isinstance(uid, int) or (os.getuid() == 0 and uid <= 0):
            for f in fds: os.close(f)
            sock.send(b"error fds")
            continue
        pid = os.fork()
        if pid == 0:   # the app
            try:
                sock.close()
                os.dup2(fds[0], 0); os.dup2(fds[1], 1); os.dup2(fds[2], 2)
                for f in fds[:3]:   # (not the fourth: its namespace, which confine joins and closes)
                    if f > 2: os.close(f)
                signal.signal(signal.SIGCHLD, signal.SIG_DFL)
                signal.signal(signal.SIGHUP, signal.SIG_DFL)
                os.setpgid(0, 0)
                if uid: confine(fds[3], uid)
                os.chdir(d)
                slate._t0 = time.monotonic()
                code = run.run_app(app_id, d)
            except SystemExit as e:
                code = e.code if isinstance(e.code, int) else 0
            except BaseException:
                sys.stderr.write(traceback.format_exc())
                code = 1
            try: sys.stdout.flush(); sys.stderr.flush()
            except Exception: pass
            os._exit(code or 0)
        for f in fds: os.close(f)
        kids[:] = [p for p in kids if _alive(p)] + [pid]
        sock.send(b"pid %d" % pid)


def _setns(ns):
    try:
        os.setns(ns, os.CLONE_NEWNS)
    except OSError as e:
        if e.errno != 38 or not os.uname().machine.startswith("arm"):
            raise
        # Kobo's glibc 2.19 libc.setns() stub returns ENOSYS even though Linux 4.9.77 implements ARM SYS_setns (375).
        import ctypes
        libc = ctypes.CDLL("libc.so.6", use_errno=True)
        if libc.syscall(375, ns, os.CLONE_NEWNS) != 0:
            err = ctypes.get_errno()
            raise OSError(err, os.strerror(err))


def confine(ns, uid):
    """The fork into its app's namespace, then no longer root (its uid and gid UID, no other group, no way back).
    Anything not as it should be: the fork ends here."""
    try:
        _setns(ns)
        os.close(ns)
        os.setgroups([])
        os.setgid(uid)
        os.setuid(uid)
    except Exception as e:
        sys.stderr.write("the warm Python: the app not started: its namespace or uid failed (%r)\n" % (e,))
        os._exit(126)
    back = True
    try: os.setuid(0)
    except OSError: back = False
    if back or os.getuid() != uid or os.geteuid() != uid or os.getgid() != uid:
        sys.stderr.write("the warm Python: the app not started: still root\n")
        os._exit(126)


def _alive(p):
    try: os.kill(p, 0); return True
    except OSError: return False


if __name__ == "__main__":
    sys.exit(main())
