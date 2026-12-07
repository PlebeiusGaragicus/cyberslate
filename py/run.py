"""
run.py — how rossini starts a Python app (`rossini pyapp-exec ID DIR` execs `python3 -I -X faulthandler run.py ID
DIR`): the SDK (this folder) and the app's folder on sys.path, the app's main.py run, its `app` looped. Anything that
goes wrong before the loop (a syntax error, a bad import) is logged whole and reported to rossini as a crash, so the
screen can say what and where, and rossini can go back to the version that worked.
"""
import os
import sys


def main():
    if len(sys.argv) < 3:
        sys.stderr.write("usage: run.py ID DIR\n")
        return 2
    return run_app(sys.argv[1], sys.argv[2])


def run_app(app_id, d):
    """Import main.py in folder D and run its `app = slate.App(...)` loop."""
    sdk = os.path.dirname(os.path.abspath(__file__))
    if sdk not in sys.path:
        sys.path.insert(0, sdk)
    if d not in sys.path:
        sys.path.insert(0, d)
    import slate
    try:
        import main   # (the app's main.py, as a module: its .pyc kept in its __pycache__, a faster start)
        app = getattr(main, "app", None)
        if not isinstance(app, slate.App):
            raise RuntimeError("main.py has no `app = slate.App(...)`")
        app._ns = vars(main)   # (its goto_NAME functions: the screens `shot ID+NAME` opens)
    except BaseException:
        import traceback   # (only now: importing it costs 0.4 s on the Kindle)
        tb = traceback.format_exc()
        slate.log("CRASH while loading %s/main.py:\n%s" % (d, tb))
        last = tb.strip().splitlines()[-1]
        where = next((ln.strip() for ln in reversed(tb.splitlines()) if ln.strip().startswith("File ")), "")
        sys.stdout.write('{"c":"crash","error":%s,"where":%s}\n' % (_q(last[:300]), _q(where[:300])))
        sys.stdout.flush()
        return 1
    app.run()
    return 0


def _q(s):
    import json
    return json.dumps(s, ensure_ascii=False)


if __name__ == "__main__":
    sys.exit(main())
