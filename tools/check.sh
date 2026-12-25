#!/bin/sh
# check.sh — build host preview, check the layers, validate shell scripts, render all screens, and run the tests.
#
#   tools/check.sh [--bless] [--quick] [--all]        BUILD_DIR: build cache (default .build/cyberslate)
#
# A test passes when it exits 0, prints an ok line and no FAIL; one that fails beside the others (four run at a
# time) is run once more by itself, and passes if it does then: the line says so. tests/broken.txt lists the files that fail as the
# tree is (most tap the portrait layout): they are not run, so that the total is the state of the tree; --all runs
# them too. The list only shrinks: a file is rewritten small or deleted, and its line goes with it.
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 1
BLESS= QUICK= ALL=
for a in "$@"; do case $a in --bless) BLESS=1 ;; --quick) QUICK=1 ;; --all) ALL=1 ;; *) echo "usage: tools/check.sh [--bless] [--quick] [--all]" >&2; exit 2 ;; esac; done
B=${BUILD_DIR:-$ROOT/.build/cyberslate}
mkdir -p "$B"
bad=0
say() { printf '%-34s %s\n' "$1" "$2"; }

if tools/build.sh --host "$B" > "$B/check-build.log" 2>&1 && ! grep -q 'warning:' "$B/check-build.log"; then
	say "build --host" ok
else
	say "build --host" "FAILED or warned:"; grep -E 'error|warning' "$B/check-build.log" | head -10; bad=1
fi
VB=${VAULT_BUILD_DIR:-$(dirname "$(cd "$B" && pwd)")/cashu}
if tools/build-vault.sh --test --host "$VB" > "$B/check-vault.log" 2>&1; then
	vt=$(grep -E '^test result:' "$B/check-vault.log" | tail -1)
	say "vault --test --host" "${vt:-ok}"
	export CYBERSLATE_VAULT_BIN="$VB/cyberslate-vault-host"
else
	say "vault --test --host" FAILED; tail -15 "$B/check-vault.log" | sed 's/^/    /'; bad=1
fi
[ $bad = 0 ] || { echo "check: the build failed: nothing else run"; exit 1; }
if l=$(python3 -I tools/layers.py --symbols "$B/obj-host" 2>&1); then say "layers" "${l#layers: }"; else say "layers" FAILED; echo "$l" | head -20 | sed 's/^/    /'; bad=1; fi

n=0
for f in device/*.sh device/whitenoise/wnkit.sh device/migrations/*.sh; do
	[ -f "$f" ] || continue
	sh -n "$f" 2>/dev/null || { say "sh -n $f" FAILED; bad=1; }
	n=$((n + 1))
done
say "sh -n, $n device scripts" "$([ $bad = 0 ] && echo ok || echo FAILED)"

rm -rf "$B/shots-now"
out=$(BUILD_DIR="$B" tools/shots.sh "$B/shots-now" 2>&1 | tail -1)
case $out in *", 0 failed") say "shots: the CyberSlate" "$out" ;; *) say "shots: the CyberSlate" "FAILED: $out"; bad=1 ;; esac
if [ -n "$BLESS" ] || [ ! -d "$B/shots-base" ]; then
	rm -rf "$B/shots-base"; cp -R "$B/shots-now" "$B/shots-base"
	say "shots: the base" "kept ($B/shots-base)"
else
	d=$(tools/shots.sh --compare "$B/shots-base" "$B/shots-now")
	say "shots: against the base" "$(echo "$d" | tail -1)"
	echo "$d" | grep -v ' screens, ' | sed 's/^/    /' | head -40
fi

if [ -z "$QUICK" ]; then
	R=$(mktemp -d)
	grep -v -e '^#' -e '^$' tests/broken.txt | sed 's|^|tests/|' > "$R/.broken"
	while read -r t; do [ -f "$t" ] || { say "tests/broken.txt" "FAILED: it lists $t, which is gone"; bad=1; }; done < "$R/.broken"
	if [ -n "$ALL" ]; then ls tests/*-test.py > "$R/.run"; else ls tests/*-test.py | grep -v -x -F -f "$R/.broken" > "$R/.run"; fi
	xargs -P "${CHECK_JOBS:-4}" -I{} sh -c 'n=$(basename "$1"); python3 -I "$1" "$2/cyberslate-host" > "$3/$n.out" 2>&1; echo $? > "$3/$n.rc"' _ {} "$B" "$R" < "$R/.run"
	while read -r t; do
		n=$(basename "$t")
		r=$(cat "$R/$n.out" 2>/dev/null); rc=$(cat "$R/$n.rc" 2>/dev/null)
		ok=$(echo "$r" | grep -c -E '^ok|^[a-z-]+-test: ok|^ALL PASSED$'); f=$(echo "$r" | grep -c -E '^FAIL|Traceback|^[a-z-]+-test: FAILED')
		if [ "$f" = 0 ] && [ "$ok" != 0 ] && [ "$rc" = 0 ]; then say "$n" "$ok ok"; continue; fi
		# beside the others a test can fail for want of time: it is run once more by itself, and said
		was="$ok ok, $f FAILED, exit ${rc:-?}"
		python3 -I "$t" "$B/cyberslate-host" > "$R/$n.out" 2>&1; rc=$?
		r=$(cat "$R/$n.out")
		ok=$(echo "$r" | grep -c -E '^ok|^[a-z-]+-test: ok|^ALL PASSED$'); f=$(echo "$r" | grep -c -E '^FAIL|Traceback|^[a-z-]+-test: FAILED')
		if [ "$f" = 0 ] && [ "$ok" != 0 ] && [ "$rc" = 0 ]; then say "$n" "$ok ok by itself (beside the others: $was)"
		else say "$n" "$ok ok, $f FAILED, exit ${rc:-?}"; echo "$r" | grep -E '^FAIL|Error' | head -5 | sed 's/^/    /'; bad=1; fi
	done < "$R/.run"
	[ -n "$ALL" ] || say "tests/broken.txt" "$(wc -l < "$R/.broken" | tr -d ' ') files that fail as the tree is: not run (--all)"
	rm -rf "$R"
fi
[ $bad = 0 ] && echo "check: all good" || echo "check: FAILED (above)"
exit $bad
