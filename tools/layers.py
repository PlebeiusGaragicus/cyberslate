#!/usr/bin/env python3
"""layers.py [--write | --prune] [--symbols OBJ_DIR] — the layers of docs/device-contract.md, checked by what each
file includes and (with --symbols) by the symbols each compiled object actually references via `nm`.

An app (src/apps/) reaches the system through src/shell/os.h and draws with the toolkit; the system (src/shell/,
src/runtime/, src/boot/), the toolkit, the services and the libraries name no app, but for the app table
(src/shell/app_apps.c), whose rows name each C app's screen through that app's own header. Settings' pages
(src/shell/settings/) and Tickets are screens of the system's, not apps. An `#include "x.h"` that crosses either way
is allowed only while it is a line of tools/layers.txt, the list of the ones that were there when the check was made.
The list only shrinks: a crossing not on it fails, and so does a line whose crossing is gone (delete the line with the
include, or --prune, which drops the lines that are gone and adds none). --write makes the list from the tree as it
is: for the first day, or when a file with a crossing is moved, not for a new include.
--symbols OBJ_DIR checks compiled .o files with `nm -g`: no system/toolkit object outside app_apps.o may reference a
symbol defined in src/apps/, and no app object may reference a system symbol not declared in os.h (or its sub-headers).
"""
import glob
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src")
LIST = os.path.join(ROOT, "tools", "layers.txt")
SYSTEM = ("shell", "runtime", "boot")
BELOW = ("daemons", "audio", "sidecars")        # the services and their helpers: what an app never names
DOOR = "src/shell/os.h"                         # the one system header an app may include
TABLE = "src/shell/app_apps.c"                  # the one system file that may include an app's header


def layer(path):
    top = path.split("/")[1]
    return "apps" if top == "apps" else "system" if top in SYSTEM else "below" if top in BELOW else top


def crossings():
    files, where = [], {}
    for d, _, names in os.walk(SRC):
        if "third_party" in d or "/vault" in d:
            continue
        for n in names:
            if n.endswith((".c", ".h")):
                p = os.path.relpath(os.path.join(d, n), ROOT)
                files.append(p)
                if n.endswith(".h"):
                    where.setdefault(n, []).append(p)
    twice = sorted(n for n, ps in where.items() if len(ps) > 1)
    if twice:
        sys.exit("layers: two headers share a name, so an include cannot be placed: " + ", ".join(twice))
    out = set()
    for f in sorted(files):
        mine = layer(f)
        with open(os.path.join(ROOT, f), errors="replace") as fh:
            for m in re.finditer(r'^[ \t]*#[ \t]*include[ \t]+"([^"]+)"', fh.read(), re.M):
                h = where.get(os.path.basename(m.group(1)))
                if not h:
                    continue                    # a library's header (FBInk, BearSSL), not one of ours
                h = h[0]
                theirs = layer(h)
                up = mine == "apps" and theirs in ("system", "below") and h != DOOR
                down = mine != "apps" and theirs == "apps" and f != TABLE
                toolkit_up = mine == "toolkit" and theirs == "system"
                if up or down or toolkit_up:
                    out.add(f + " " + h)
    return out


def check_symbols(objdir, listed):
    file_layer = {}
    for d, _, names in os.walk(SRC):
        if "third_party" in d or "/vault" in d:
            continue
        for n in names:
            if n.endswith(".c"):
                p = os.path.relpath(os.path.join(d, n), ROOT)
                file_layer[os.path.splitext(n)[0]] = (layer(p), p)
    allowed_below = {}
    for entry in listed:
        src_f, hdr_f = entry.split()
        allowed_below.setdefault(src_f, set()).add(os.path.splitext(os.path.basename(hdr_f))[0])
    defs, undefs = {}, {}
    objs = sorted(glob.glob(os.path.join(objdir, "*.o")))
    if not objs:
        print("FAIL --symbols: no .o files in " + objdir)
        return 1
    for o in objs:
        base = os.path.splitext(os.path.basename(o))[0]
        for line in subprocess.check_output(["nm", "-g", o], text=True).splitlines():
            p = line.split()
            if len(p) == 2 and p[0] == "U":
                undefs.setdefault(base, set()).add(p[1].lstrip("_"))
            elif len(p) == 3 and p[1] in ("T", "D", "B", "R", "S", "C"):
                defs[p[2].lstrip("_")] = base
    os_headers = ("src/shell/os.h", "src/shell/player_ui.h", "src/runtime/chatdoor.h",
                  "src/runtime/speak.h", "src/runtime/bookdirs.h", "src/runtime/voices.h")
    os_decls = "\n".join(open(os.path.join(ROOT, h), errors="replace").read() for h in os_headers)
    os_words = set(re.findall(r"\b[A-Za-z_][A-Za-z0-9_]*\b", os_decls))
    bad = []
    for mod, syms in sorted(undefs.items()):
        mlay, mrel = file_layer.get(mod, (None, mod))
        if not mlay:
            continue
        for s in sorted(syms):
            dmod = defs.get(s)
            if not dmod:
                continue
            dlay, drel = file_layer.get(dmod, (None, dmod))
            if not dlay:
                continue
            if mlay != "apps" and dlay == "apps" and mrel != TABLE:
                bad.append("FAIL symbol crosses down: %s -> %s (%s)" % (mrel, s, drel))
            elif mlay == "apps" and dlay == "system" and s not in os_words:
                bad.append("FAIL app references non-os.h system symbol: %s -> %s (%s)" % (mrel, s, drel))
            elif mlay == "apps" and dlay == "below" and dmod not in allowed_below.get(mrel, ()):
                bad.append("FAIL app references unlisted below-layer symbol: %s -> %s (%s)" % (mrel, s, drel))
    for line in bad:
        print(line)
    return 1 if bad else 0


def main():
    args = sys.argv[1:]
    sym_dir = None
    if "--symbols" in args:
        i = args.index("--symbols")
        if i + 1 >= len(args):
            sys.exit("layers: --symbols needs OBJ_DIR")
        sym_dir = args[i + 1]
    now = crossings()
    if "--write" in args:
        with open(LIST, "w") as fh:
            fh.write("".join(x + "\n" for x in sorted(now)))
        print("layers: %d includes across the line written to tools/layers.txt" % len(now))
        return 0
    with open(LIST) as fh:
        listed = {x.strip() for x in fh if x.strip() and not x.startswith("#")}
    if "--prune" in args:
        with open(LIST, "w") as fh:
            fh.write("".join(x + "\n" for x in sorted(listed & now)))
        print("layers: %d lines whose include is gone taken off tools/layers.txt" % len(listed - now))
        listed &= now
    new, gone = sorted(now - listed), sorted(listed - now)
    for x in new:
        print("FAIL a new include across the line: %s -> %s" % tuple(x.split()))
    for x in gone:
        print("FAIL tools/layers.txt lists an include that is gone (delete its line): " + x)
    if new or gone:
        return 1
    if sym_dir and check_symbols(sym_dir, listed):
        return 1
    up = sum(1 for x in now if x.startswith("src/apps/"))
    sym = ", 0 symbol crossings" if sym_dir else ""
    print("layers: ok, %d includes across the line left (%d an app's, %d the system's%s)" % (len(now), up, len(now) - up, sym))
    return 0


if __name__ == "__main__":
    sys.exit(main())
