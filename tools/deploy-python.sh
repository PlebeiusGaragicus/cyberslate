#!/bin/sh
# tools/deploy-python.sh [--dry] [HOST] — the Python apps' interpreter (CPython 3.14.7, tools/build-python.sh) to a
# CyberSlate's /mnt/us/python3 (2026-11-29). Rarely: the interpreter changes with this repo's build of it, not with
# the apps (those go with tools/deploy-rossini.sh). HOST: cyberslate.local (the default).
#   - builds it if BUILD_DIR (default .build/python) has none;
#   - its stamp (the version and the binary's md5) against /mnt/us/python3/VERSION on the Kindle: the same, nothing sent;
#   - else the tree goes over as one tar into /mnt/us/python3.new, then replaces /mnt/us/python3 (an app opened meanwhile
#     finds the old one or the new one, never half of one). Nothing is restarted: the next app start uses it.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
HOST=cyberslate.local DRY=0
for a in "$@"; do case "$a" in --dry) DRY=1 ;; -*) echo "usage: tools/deploy-python.sh [--dry] [HOST]" >&2; exit 1 ;; *) HOST=$a ;; esac; done
B=${BUILD_DIR:-$ROOT/.build/python}
O=$B/out/mnt/us/python3
[ -x "$O/bin/python3.14" ] || "$ROOT/tools/build-python.sh" "$B"
STAMP="3.14.7 $(md5 -q "$O/bin/python3.14" 2>/dev/null || md5sum < "$O/bin/python3.14" | cut -c1-32)"
K() { "$ROOT/tools/kssh" "$HOST" -o ConnectTimeout=10 -o BatchMode=yes "$@"; }
K 'test -d /mnt/us/rossini' || { echo "deploy-python: $HOST has no /mnt/us/rossini: not a CyberSlate" >&2; exit 1; }
HAVE=$(K 'cat /mnt/us/python3/VERSION 2>/dev/null' || true)
if [ "$HAVE" = "$STAMP" ]; then echo "deploy-python: $HOST has it already ($STAMP)"; exit 0; fi
echo "deploy-python: $HOST has '${HAVE:-nothing}', sending $STAMP ($(du -sh "$O" | cut -f1))"
[ $DRY = 1 ] && exit 0
printf '%s\n' "$STAMP" > "$O/VERSION"
(cd "$B/out/mnt/us" && COPYFILE_DISABLE=1 tar --no-xattrs -czf - python3) |
	K 'rm -rf /mnt/us/python3.new && mkdir /mnt/us/python3.new && tar -xzf - -C /mnt/us/python3.new &&
	   rm -rf /mnt/us/python3.old && { [ ! -d /mnt/us/python3 ] || mv /mnt/us/python3 /mnt/us/python3.old; } &&
	   mv /mnt/us/python3.new/python3 /mnt/us/python3 && rm -rf /mnt/us/python3.new /mnt/us/python3.old &&
	   /mnt/us/python3/bin/python3.14 -c "import sys, json, sqlite3; print(\"python\", sys.version.split()[0], \"ok\")"'
echo "deploy-python: done"
