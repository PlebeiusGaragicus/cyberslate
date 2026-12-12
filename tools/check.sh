#!/bin/sh
# check.sh — build host preview, validate shell scripts, render all screens, and run tap tests.
#
#   tools/check.sh [--bless] [--quick]        BUILD_DIR: build cache (default .build/rossini)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 1
BLESS= QUICK=
for a in "$@"; do case $a in --bless) BLESS=1 ;; --quick) QUICK=1 ;; *) echo "usage: tools/check.sh [--bless] [--quick]" >&2; exit 2 ;; esac; done
B=${BUILD_DIR:-$ROOT/.build/rossini}
mkdir -p "$B"
bad=0
say() { printf '%-34s %s\n' "$1" "$2"; }

if tools/build-rossini.sh --host "$B" > "$B/check-build.log" 2>&1 && ! grep -q 'warning:' "$B/check-build.log"; then
	say "build --host" ok
else
	say "build --host" "FAILED or warned:"; grep -E 'error|warning' "$B/check-build.log" | head -10; bad=1
fi
VB=${VAULT_BUILD_DIR:-$(dirname "$(cd "$B" && pwd)")/cashu}
if tools/build-vault.sh --test --host "$VB" > "$B/check-vault.log" 2>&1; then
	vt=$(grep -E '^test result:' "$B/check-vault.log" | tail -1)
	say "vault --test --host" "${vt:-ok}"
	export ROSSINI_VAULT_BIN="$VB/rossini-vault-host"
else
	say "vault --test --host" FAILED; tail -15 "$B/check-vault.log" | sed 's/^/    /'; bad=1
fi
[ $bad = 0 ] || { echo "check: the build failed: nothing else run"; exit 1; }

n=0
for f in device/*.sh device/sshd/sshd.sh device/whitenoise/wnkit.sh device/scriptlets/*.sh device/migrations/*.sh; do
	[ -f "$f" ] || continue
	sh -n "$f" 2>/dev/null || { say "sh -n $f" FAILED; bad=1; }
	n=$((n + 1))
done
say "sh -n, $n device scripts" "$([ $bad = 0 ] && echo ok || echo FAILED)"

rm -rf "$B/shots-now"
out=$(BUILD_DIR="$B" tools/shots-rossini.sh "$B/shots-now" 2>&1 | tail -1)
case $out in *", 0 failed") say "shots: the CyberSlate" "$out" ;; *) say "shots: the CyberSlate" "FAILED: $out"; bad=1 ;; esac
if [ -n "$BLESS" ] || [ ! -d "$B/shots-base" ]; then
	rm -rf "$B/shots-base"; cp -R "$B/shots-now" "$B/shots-base"
	say "shots: the base" "kept ($B/shots-base)"
else
	d=$(tools/shots-rossini.sh --compare "$B/shots-base" "$B/shots-now")
	say "shots: against the base" "$(echo "$d" | tail -1)"
	echo "$d" | grep -v ' screens, ' | sed 's/^/    /' | head -40
fi

if [ -z "$QUICK" ]; then
	R=$(mktemp -d)
	ls tools/*-test.py | xargs -P "${CHECK_JOBS:-6}" -I{} sh -c 'python3 -I "$1" "$2/rossini-host" > "$3/$(basename "$1").out" 2>&1' _ {} "$B" "$R"
	for t in tools/*-test.py; do
		r=$(cat "$R/$(basename "$t").out" 2>/dev/null)
		ok=$(echo "$r" | grep -c -E '^ok|^[a-z-]+-test: ok|^ALL PASSED$'); f=$(echo "$r" | grep -c -E '^FAIL|Traceback|^[a-z-]+-test: FAILED')
		if [ "$f" = 0 ] && [ "$ok" != 0 ]; then say "$(basename "$t")" "$ok ok"
		else say "$(basename "$t")" "$ok ok, $f FAILED"; echo "$r" | grep -E '^FAIL|Error' | head -5 | sed 's/^/    /'; bad=1; fi
	done
	rm -rf "$R"
fi
[ $bad = 0 ] && echo "check: all good" || echo "check: FAILED (above)"
exit $bad
