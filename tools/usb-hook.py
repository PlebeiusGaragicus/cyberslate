#!/usr/bin/env python3
"""usb-hook.py [--startup] VOLUME — turn on CyberSlate at boot over USB alone, for a Kobo that starts into stock Kobo.

With the Kobo plugged in and its drive mounted (tap Connect on it; VOLUME is /Volumes/KOBOeReader on a Mac), this
writes VOLUME/.kobo/KoboRoot.tgz holding two files and nothing else: device/hook-once.sh as
/opt/cyberslate/hook-once.sh and device/hook-once.rules as /etc/udev/rules.d/99-cyberslate-hook-once.rules. Eject
the drive: the Kobo unpacks it and restarts (its own way of taking an update), udev runs hook-once.sh once, which
runs `kobo-startup.sh on`, deletes itself and its rule, and restarts into CyberSlate. What it did is afterwards in
VOLUME/cyberslate/logs/hook-once.txt.

--startup sends device/kobo-startup.sh alone, as /opt/cyberslate/kobo-startup.sh: a mended start-up script for a
Kobo whose hook is already in and whose CyberSlate cannot be reached (the Kobo restarts into it).

For a Kobo that already has CyberSlate in /opt/cyberslate (tools/deploy.sh put it there) and no network to reach it
by: with SSH, `kobo-startup.sh on` or Settings > Start up, and tools/deploy.sh, do the same.
"""
import io
import os
import sys
import tarfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOOK = (("device/hook-once.sh", "opt/cyberslate/hook-once.sh", 0o755),
        ("device/hook-once.rules", "etc/udev/rules.d/99-cyberslate-hook-once.rules", 0o644))
STARTUP = (("device/kobo-startup.sh", "opt/cyberslate/kobo-startup.sh", 0o755),)


def main():
    args = [a for a in sys.argv[1:] if a != "--startup"]
    if len(args) != 1 or args[0].startswith("-"):
        sys.exit(__doc__)
    files = STARTUP if "--startup" in sys.argv[1:] else HOOK
    kobo = os.path.join(args[0], ".kobo")
    out = os.path.join(kobo, "KoboRoot.tgz")
    if not os.path.isdir(kobo):
        sys.exit("usb-hook: %s is not a Kobo's drive (no .kobo folder)" % args[0])
    if os.path.exists(out):
        sys.exit("usb-hook: %s is already there: an update waits to be taken; not replaced" % out)
    buf = io.BytesIO()
    # files only, owned by root: a folder's entry would set that folder's owner and mode on the Kobo's root
    with tarfile.open(fileobj=buf, mode="w:gz", format=tarfile.USTAR_FORMAT) as tar:
        for src, name, mode in files:
            data = open(os.path.join(ROOT, src), "rb").read()
            ti = tarfile.TarInfo(name)
            ti.size, ti.mode, ti.uid, ti.gid, ti.uname, ti.gname = len(data), mode, 0, 0, "root", "root"
            ti.mtime = int(os.path.getmtime(os.path.join(ROOT, src)))
            tar.addfile(ti, io.BytesIO(data))
    with open(out, "wb") as f:
        f.write(buf.getvalue())
        f.flush()
        os.fsync(f.fileno())
    with tarfile.open(out) as tar:   # read back from the drive: what the Kobo will unpack
        for ti in tar.getmembers():
            print("%s %o %s:%s %d bytes" % (ti.name, ti.mode, ti.uname, ti.gname, ti.size))
    print("usb-hook: written to %s; eject the drive and the Kobo takes it" % out)


if __name__ == "__main__":
    main()
