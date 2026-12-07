#!/bin/sh
# vibecode.sh — the agent's side of Vibe code (rossini/src/apps/app_vibecode.c, 2026-11-13): what the user wrote on the
# CyberSlate about what should change. A ticket is #N (2026-11-14), or its file's T-ID.
#
# Every ticket is copied into the repo (vibecode/, not in git) by `sync`, which also writes `seen: DATE` into the new
# ones on the Kindle (the app's ✓ and its Seen tab), so the work can go on while the Kindle is out on a walk (the user,
# 2026-11-16: "when you connect you should really pull new tickets, then mark them as 'seen' on the device").
#
#   tools/vibecode.sh sync            from the Kindle: every ticket (+ screenshots not here yet), the new ones marked
#                                     seen there; the ones marked done here meanwhile marked done there first. Prints
#                                     the new ones. Not answering: says so, the local copies stay as they are
#   tools/vibecode.sh [list] [--new|--done|--ignored|--all]   the local copies: open ones (--new: those the last sync
#                                     brought; --ignored: marked ignored on the Kindle, its … menu, 2026-11-16)
#   tools/vibecode.sh dump [--new|--done|--ignored|--all]     … in full, newest first, each after a "=== #N T-ID" line
#   tools/vibecode.sh show N          one in full, and its screenshot's path (vibecode/T-….png)
#   tools/vibecode.sh done N          mark it done here, and on the Kindle if it answers (else at the next sync)
#   tools/vibecode.sh ignore N        mark it ignored, the same way (the user's: not to work on)
#   tools/vibecode.sh logs N [MIN]    (the Kindle) every log line (logs/*.txt) from MIN minutes (15) before it to 2 after
#
# Files: /mnt/us/rossini/vibecode/T-YYYYMMDD-HHMMSS.txt (+ .png) on the Kindle, the same names in vibecode/ here
# (VIBE_LOCAL), plus .synced (the last sync's time) and .new (what it brought). A ticket gone from the Kindle (the
# user deleted it) moves to vibecode/deleted/. HOST: VIBE_HOST, default cyberslate.local.

ROOT=$(cd "$(dirname "$0")/.." && pwd)
HOST=${VIBE_HOST:-cyberslate.local}
D=/mnt/us/rossini/vibecode
L=${VIBE_LOCAL:-$ROOT/vibecode}
k() { "$ROOT/tools/kssh" "$HOST" "$@"; }
field() { sed -n "s/^$1: //p" "$2" | head -1; }
need_local() {
	ls "$L"/T-*.txt > /dev/null 2>&1 && return 0
	echo "vibecode: no local copies yet: tools/vibecode.sh sync (with the Kindle on SSH)" >&2
	exit 1
}
# a ticket's T-ID from N, #N or T-ID (the local copies)
tid() {
	case "$1" in
	T-[0-9]*-[0-9]*) echo "$1" ;;
	'#'[0-9]* | [0-9]*)
		n=${1#\#}
		case "$n" in *[!0-9]*) echo "vibecode: not a ticket: $1" >&2; exit 2 ;; esac
		need_local
		f=$(grep -l "^number: $n\$" "$L"/T-*.txt 2>/dev/null | head -1)
		[ -n "$f" ] || { echo "vibecode: no ticket #$n here (tools/vibecode.sh sync?)" >&2; exit 1; }
		f=${f##*/}
		echo "${f%.txt}" ;;
	*) echo "vibecode: not a ticket: $1" >&2; exit 2 ;;
	esac
}
# the local tickets a filter keeps, newest first: open (default), --new, --done, --all
pick() {
	need_local
	for f in $(ls -r "$L"/T-*.txt); do
		id=${f##*/}
		id=${id%.txt}
		s=$(field status "$f")
		case "$1" in
		--all) ;;
		--done) [ "$s" = done ] || continue ;;
		--ignored) [ "$s" = ignored ] || continue ;;
		--new) grep -qx "$id" "$L/.new" 2>/dev/null || continue ;;
		'') [ "$s" != done ] && [ "$s" != ignored ] || continue ;;
		*) echo "vibecode: filter: $1 (--new, --done, --ignored, --all)" >&2; exit 2 ;;
		esac
		echo "$f"
	done
}
synced() { [ -f "$L/.synced" ] && echo "last sync: $(cat "$L/.synced")" || echo "never synced"; }

case "${1:-list}" in
sync | pull)
	mkdir -p "$L"
	names=$(k "cd $D 2>/dev/null && ls" 2>/dev/null) || {
		echo "vibecode: $HOST isn't answering (asleep, away, or SSH off): the local copies stay ($(synced))"
		exit 1
	}
	before=$(cd "$L" && ls T-*.txt 2>/dev/null)
	# (marks made here while the Kindle was away, .pending "ID STATUS": only those go there; since 2026-11-16 the Kindle
	# reopens and ignores too, so every local "done" pushed again would undo a Mark as open made there)
	dones=; [ -f "$L/.pending" ] && dones=$(tr ' ' ':' < "$L/.pending" | tr '\n' ' ')
	pngs=
	for n in $names; do
		case "$n" in T-*.png) [ -f "$L/$n" ] || pngs="$pngs $n" ;; esac
	done
	when=$(TZ=PST8PDT date '+%Y-%m-%d %H:%M %Z')
	tmp="$L/.pull.tar"
	# (one call: done marks there, seen on the new ones, then every .txt and the missing screenshots)
	k "cd $D || exit 1
		for p in $dones; do id=\${p%%:*}; st=\${p#*:}; [ -f \$id.txt ] && ! grep -q \"^status: \$st\" \$id.txt && sed -i \"s/^status: .*/status: \$st/\" \$id.txt && echo \$id >&2; done
		for f in T-*.txt; do grep -q '^seen: ' \$f || sed -i '/^status: /a seen: $when' \$f; done
		tar cf - T-*.txt $pngs" > "$tmp" 2> "$L/.sent" || { echo "vibecode: the pull failed: the local copies stay"; grep -v "^T-" "$L/.sent" 2>/dev/null; rm -f "$tmp" "$L/.sent"; exit 1; }
	(cd "$L" && tar xf "$tmp") || { echo "vibecode: the pull's archive didn't unpack"; rm -f "$tmp"; exit 1; }
	rm -f "$tmp" "$L/.pending"
	# gone from the Kindle (deleted there): out of the way, kept
	for f in "$L"/T-*.txt; do
		b=${f##*/}
		echo "$names" | grep -qx "$b" && continue
		mkdir -p "$L/deleted"
		mv "$f" "$L/deleted/"
		[ -f "${f%.txt}.png" ] && mv "${f%.txt}.png" "$L/deleted/"
		echo "#$(field number "$L/deleted/$b") is gone from the Kindle: moved to vibecode/deleted/"
	done
	: > "$L/.new"
	for f in $(cd "$L" && ls -r T-*.txt); do
		echo "$before" | grep -qx "$f" || echo "${f%.txt}" >> "$L/.new"
	done
	echo "$when" > "$L/.synced"
	total=$(ls "$L"/T-*.txt | wc -l | tr -d ' ')
	open=$(grep -L '^status: \(done\|ignored\)' "$L"/T-*.txt | wc -l | tr -d ' ')
	nnew=$(wc -l < "$L/.new" | tr -d ' ')
	sent=$(grep '^T-' "$L/.sent" 2>/dev/null)
	rm -f "$L/.sent"
	echo "synced $when: $total tickets here ($open open), $nnew new${sent:+; marked on the Kindle:$(for id in $sent; do printf ' #%s' "$(field number "$L/$id.txt")"; done)}"
	[ "$nnew" = 0 ] || "$0" list --new ;;
list)
	for f in $(pick "${2:-}") ; do
		printf '#%-4s %-5s %-12s %s\n' "$(field number "$f")" "$(field status "$f")" "$(field from "$f")" "$(sed '1,/^$/d' "$f" | head -1 | cut -c1-90)"
	done
	synced >&2 ;;
dump)
	for f in $(pick "${2:-}"); do
		id=${f##*/}
		echo "=== #$(field number "$f") ${id%.txt}"
		cat "$f"
		[ -f "${f%.txt}.png" ] && echo "(screenshot: ${f%.txt}.png)"
		echo
	done
	synced >&2 ;;
show)
	id=$(tid "$2") || exit $?
	cat "$L/$id.txt"
	[ -f "$L/$id.png" ] && echo "(screenshot: $L/$id.png)"
	exit 0 ;;
done | ignore)
	id=$(tid "$2") || exit $?
	st=done; [ "$1" = ignore ] && st=ignored
	sed -i '' "s/^status: .*/status: $st/" "$L/$id.txt"
	if k "sed -i 's/^status: .*/status: $st/' $D/$id.txt" 2>/dev/null; then echo "#${2#\#} $st (here and on the Kindle)"
	else echo "$id $st" >> "$L/.pending"; echo "#${2#\#} $st here; the Kindle isn't answering: it goes there at the next sync"; fi ;;
logs)
	id=$(tid "$2") || exit $?
	min=${3:-15}
	case "$min" in '' | *[!0-9]*) echo "vibecode: minutes: $min" >&2; exit 2 ;; esac
	# T-YYYYMMDD-HHMMSS is the Kindle's local time, as the logs' "YYYY-MM-DD HH:MM:SS" (the Mac's date, not BusyBox's)
	t=$(TZ=PST8PDT date -j -f %Y%m%d-%H%M%S "${id#T-}" +%s) || exit 1
	from=$(TZ=PST8PDT date -j -r $((t - min * 60)) '+%Y-%m-%d %H:%M:%S')
	to=$(TZ=PST8PDT date -j -r $((t + 120)) '+%Y-%m-%d %H:%M:%S')
	echo "logs from $from to $to (ticket $id):"
	k "cd /mnt/us/rossini/logs && for f in *.txt; do awk -v a='$from' -v b='$to' -v f=\$f '{ s = \$1 \" \" \$2 }
		s >= a && s <= b { print f \": \" \$0 }' \$f; done | sort -t: -k2" ;;
*) sed -n '2,22p' "$0"; exit 2 ;;
esac
