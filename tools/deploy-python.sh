#!/bin/sh
# tools/deploy-python.sh [--dry] [HOST] — the Python apps' interpreter (CPython 3.14.7, tools/build-python.sh) to a
# CyberSlate's PY_PREFIX (/opt/python3). Rarely: the interpreter changes with this repo's build of it, not with
# the apps (those go with tools/deploy.sh). HOST: tools/kssh's (ssh/kobo_host) unless given.
#   - builds it if BUILD_DIR (default .build/python-kobo) has none;
#   - its stamp (the version and the binary's md5) against PY_PREFIX/VERSION on the device: the same, nothing sent;
#   - else the tree goes over as one tar into PY_PREFIX.new, then replaces PY_PREFIX (an app opened meanwhile
#     finds the old one or the new one, never half of one). Nothing is restarted: the next app start uses it.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
HOST= DRY=0
for a in "$@"; do case "$a" in --dry) DRY=1 ;; -*) echo "usage: tools/deploy-python.sh [--dry] [HOST]" >&2; exit 1 ;; *) HOST=$a ;; esac; done
PY_PREFIX=${PY_PREFIX:-/opt/python3}
export PY_PREFIX
B=${BUILD_DIR:-$ROOT/.build/python-kobo}
O=$B/out$PY_PREFIX
[ -x "$O/bin/python3.14" ] || "$ROOT/tools/build-python.sh" "$B"
STAMP="3.14.7 $(md5 -q "$O/bin/python3.14" 2>/dev/null || md5sum < "$O/bin/python3.14" | cut -c1-32)"
K() { "$ROOT/tools/kssh" ${HOST:+"$HOST"} -o ConnectTimeout=10 -o BatchMode=yes "$@"; }
N=${HOST:-the slate}
K 'test -d /opt/cyberslate || test -d /mnt/us/cyberslate' || { echo "deploy-python: $N is not a CyberSlate" >&2; exit 1; }
HAVE=$(K "cat $PY_PREFIX/VERSION 2>/dev/null" || true)
if [ "$HAVE" = "$STAMP" ]; then echo "deploy-python: $N has it already ($STAMP)"; exit 0; fi
echo "deploy-python: $N has '${HAVE:-nothing}', sending $STAMP ($(du -sh "$O" | cut -f1))"
[ $DRY = 1 ] && exit 0
printf '%s\n' "$STAMP" > "$O/VERSION"
P=$PY_PREFIX
# (kssh feeds the device's shell its commands on stdin: the tree goes inside them, as base64)
{
	echo 'set -e'
	echo "rm -rf $P.new && mkdir -p $P.new"
	echo "base64 -d <<'TAREOF' | tar -xzf - -C $P.new"
	(cd "${O%/*}" && COPYFILE_DISABLE=1 tar --no-xattrs -czf - "${O##*/}") | base64
	echo ''
	echo 'TAREOF'
	echo "rm -rf $P.old && { [ ! -d $P ] || mv $P $P.old; }"
	echo "mv $P.new/${P##*/} $P && rm -rf $P.new $P.old"
	echo "$P/bin/python3.14 -c 'import sys, json, sqlite3; print(\"python\", sys.version.split()[0], \"ok\")'"
} | K
echo "deploy-python: done"
