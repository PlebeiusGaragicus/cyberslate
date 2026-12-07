#!/bin/sh
# cmds.sh on [MD5] | off | build | status — our apps in Amazon's search bar, Kindle Basic 2024.
#
# KPPMainAppV2 reads ";command" → "script args" from /app/kpp_app_cmds.json, on the read-only root
# filesystem (the jailbreak added ;kpm ;log ;kmclog there). "on" adds ours, all running launch.sh:
#   ;bot → chat    ;cal → calendar    (the user's names, 2026-10-29)
# "off" puts the original back. "on" always builds from the saved original, and refuses unless the
# file now is that original (md5 below = the 2026-10-13 firmware pull) or a table it installed
# itself (backup/installed.md5; f5166380… = the first one, 2026-10-29); with MD5 it also refuses
# unless the new file is the one checked on the Mac. The root filesystem is writable only while the file is copied in (a temp
# file in /app, then a rename, so a cut never leaves half a file), then read-only again.
# The original is kept in /mnt/us/rossini/backup/ (and in the firmware pull). "build" prints the
# new file (CMDS_SRC= the original to build from; the Mac check uses the firmware pull's copy).

F=/app/kpp_app_cmds.json
DIR=/mnt/us/rossini
ORIG=$DIR/backup/kpp_app_cmds.json.orig
ORIG_MD5=0d665b3ee20c13c270bbaa3ab9ca9e55
LAUNCH=$DIR/launch.sh
ENTRIES="bot chat
cal calendar"
INSTALLED=$DIR/backup/installed.md5
FIRST_MD5=f5166380a813a85ad80a1f9980f9034a

md5() { md5sum "$1" | cut -d' ' -f1; }
root_ro() { grep -q '^/dev/root / [a-z0-9]* ro[, ]' /proc/mounts; }

# build — the original with our entries before its closing brace (it ends `…kmclog.sh"` NL `}`)
build() {
	sed '$d' "${CMDS_SRC:-$ORIG}" | sed '$s/"$/",/'
	total=$(echo "$ENTRIES" | wc -l)
	echo "$ENTRIES" | {
		n=0
		while read -r cmd app; do
			n=$((n + 1))
			[ $n -lt $total ] && comma=, || comma=
			printf '\t";%s":\t"%s %s"%s\n' "$cmd" "$LAUNCH" "$app" "$comma"
		done
	}
	printf '}'
}

# put FILE — copy FILE over $F with the root filesystem writable only meanwhile
put() {
	mount -o remount,rw / || { echo "cmds: remount rw failed"; return 1; }
	cp "$1" /app/.kpp_app_cmds.json.new && chmod 755 /app/.kpp_app_cmds.json.new && sync &&
		mv /app/.kpp_app_cmds.json.new "$F"
	r=$?
	rm -f /app/.kpp_app_cmds.json.new
	sync
	mount -o remount,ro / || echo "cmds: remount ro FAILED: run 'mount -o remount,ro /'"
	root_ro && echo "cmds: root filesystem read-only again"
	return $r
}

case "$1" in
build)
	build ;;
on)
	cur=$(md5 $F)
	case " $ORIG_MD5 $FIRST_MD5 $(tr "\n" " " < $INSTALLED 2>/dev/null) " in   # (one line: the list has one md5 per line)
	*" $cur "*) ;;
	*) echo "cmds: refusing: $F is neither the original nor one of ours (md5 $cur)"; exit 1 ;;
	esac
	mkdir -p $DIR/backup
	[ -f $ORIG ] || { [ "$cur" = "$ORIG_MD5" ] && cp $F $ORIG; }
	[ "$(md5 $ORIG)" = "$ORIG_MD5" ] || { echo "cmds: refusing: backup $ORIG differs from the original"; exit 1; }
	build > /tmp/kpp_app_cmds.json.new
	new=$(md5 /tmp/kpp_app_cmds.json.new)
	if [ "$cur" = "$new" ]; then echo "cmds: already on"; rm -f /tmp/kpp_app_cmds.json.new; exit 0; fi
	if [ -n "$2" ] && [ "$2" != "$new" ]; then
		echo "cmds: refusing: built file md5 $new, expected $2"; exit 1
	fi
	put /tmp/kpp_app_cmds.json.new || exit 1
	rm -f /tmp/kpp_app_cmds.json.new
	[ "$(md5 $F)" = "$new" ] || { echo "cmds: $F is not what was written!"; exit 1; }
	echo "$new" >> $INSTALLED
	echo "cmds: on ($new); KPPMainApp reads it when it starts: restart kppmainapp" ;;
off)
	grep -q 'rossini/launch.sh' $F || { echo "cmds: already off"; exit 0; }
	[ "$(md5 $ORIG)" = "$ORIG_MD5" ] || { echo "cmds: refusing: no good backup at $ORIG"; exit 1; }
	put $ORIG || exit 1
	[ "$(md5 $F)" = "$ORIG_MD5" ] && echo "cmds: off (original restored)" || { echo "cmds: restore failed!"; exit 1; } ;;
status)
	grep -q 'rossini/launch.sh' $F && echo "on" || echo "off"
	echo "$F md5 $(md5 $F)"; root_ro && echo "root filesystem read-only" || echo "root filesystem WRITABLE" ;;
*)
	echo "usage: cmds.sh on [MD5] | off | build | status"; exit 2 ;;
esac
