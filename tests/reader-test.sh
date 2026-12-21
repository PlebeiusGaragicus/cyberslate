#!/bin/sh
# reader-test.sh — run the host ingest over a corpus and report what happened.
#
#   tests/reader-test.sh BUILD_DIR CORPUS_DIR [CACHE_DIR]
#
# BUILD_DIR is the host build (tools/build.sh --host …); CORPUS_DIR holds
# .epub files (Standard Ebooks, Project Gutenberg, calibre output, the broken
# fixtures from tests/reader-fixtures.sh). Each book gets a one-line verdict and
# its ingest log is kept under CACHE_DIR (default /tmp/reader-cache).
set -e
B=${1:?usage: reader-test.sh BUILD_DIR CORPUS_DIR [CACHE_DIR]}
CORPUS=${2:?usage: reader-test.sh BUILD_DIR CORPUS_DIR [CACHE_DIR]}
CACHE=${3:-/tmp/reader-cache}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
HOST=$B/cyberslate-host
[ -x "$HOST" ] || { echo "no $HOST — run: tools/build.sh --host $B" >&2; exit 1; }
mkdir -p "$CACHE"

pass=0; refuse=0; fail=0
for f in "$CORPUS"/*.epub; do
	[ -e "$f" ] || continue
	name=$(basename "$f")
	out=$(CYBERSLATE_DIR=$ROOT CYBERSLATE_LOG=/dev/null "$HOST" reader-ingest "$f" "$CACHE" 2>&1) || true
	if printf '%s' "$out" | grep -q '^REFUSED:'; then
		reason=$(printf '%s\n' "$out" | grep '^REFUSED:' | head -1 | sed 's/^REFUSED: //')
		printf 'refused  %-28s %s\n' "$name" "$reason"
		refuse=$((refuse + 1))
	elif printf '%s' "$out" | grep -q '^wrote '; then
		printf 'ok       %-28s %s\n' "$name" "$(printf '%s\n' "$out" | grep '^wrote ' | head -1)"
		pass=$((pass + 1))
	else
		printf 'FAILED   %-28s %s\n' "$name" "$(printf '%s\n' "$out" | head -1)"
		fail=$((fail + 1))
	fi
done
printf '\n%d ok, %d refused, %d failed (cache: %s)\n' "$pass" "$refuse" "$fail" "$CACHE"
[ "$fail" -eq 0 ]
