#!/bin/sh
# hook-once.sh — CyberSlate turned on at boot with no network and no SSH, for a Kobo that starts into stock.
#
# tools/usb-hook.py puts this file and a udev rule on the Kobo as .kobo/KoboRoot.tgz over USB (stock rcS unpacks it
# at the next boot and restarts). udev then runs it once: it removes its rule, runs `kobo-startup.sh on` (the
# reversible two-line hook in /etc/init.d/rcS, the stock file kept beside it), removes itself, and, only if the hook
# is in, restarts the Kobo into CyberSlate once the Kobo's own start-up has finished. What it did is in
# /mnt/onboard/cyberslate/logs/hook-once.txt, which USB can read.
#
# It can never run twice: the rule goes first (if it cannot be removed, nothing else is done), and a marker is kept.
# Nothing of the way back is touched: the boot-once failsafe, /mnt/onboard/KOBO and Settings > Kobo are as before.
PATH=/sbin:/bin:/usr/sbin:/usr/bin
export PATH
DIR=${CYBERSLATE_DIR:-/opt/cyberslate}
RULE=${HOOK_ONCE_RULE:-/etc/udev/rules.d/99-cyberslate-hook-once.rules}
DONE=${HOOK_ONCE_DONE:-$DIR/hook-once.done}
LOCK=${HOOK_ONCE_LOCK:-/tmp/cyberslate-hook-once.lock}
LOG=${HOOK_ONCE_LOG:-$DIR/hook-once.log}
SEEN=${HOOK_ONCE_SEEN:-/mnt/onboard/cyberslate/logs/hook-once.txt}
RCS=${CYBERSLATE_KOBO_RCS:-/etc/init.d/rcS}
REBOOT=${HOOK_ONCE_REBOOT:-reboot}
WAIT=${HOOK_ONCE_WAIT:-90}
SETTLE=${HOOK_ONCE_SETTLE:-20}

mkdir "$LOCK" 2>/dev/null || exit 0   # (udev runs it for more than one device: one at a time)
rm -f "$RULE"
[ -e "$RULE" ] && exit 0
if [ -e "$DONE" ]; then
	rm -f "$DIR/hook-once.sh"
	exit 0
fi
date > "$DONE" 2>/dev/null
sync
[ -e "$DONE" ] || exit 0
{
	echo "$(date '+%F %T') hook-once: turning on CyberSlate at boot"
	sh "$DIR/kobo-startup.sh" on
	echo "$(date '+%F %T') hook-once: kobo-startup.sh on: exit $?"
} >> "$LOG" 2>&1
rm -f "$DIR/hook-once.sh"
(
	n=0
	while [ "$n" -lt "$WAIT" ] && ! pidof nickel >/dev/null 2>&1; do sleep 1; n=$((n + 1)); done
	sleep "$SETTLE"
	if grep -q 'cyberslate-kobo-hook' "$RCS" 2>/dev/null; then
		echo "$(date '+%F %T') hook-once: the hook is in $RCS: restarting into CyberSlate" >> "$LOG"
		cp "$LOG" "$SEEN" 2>/dev/null
		sync
		$REBOOT
	else
		echo "$(date '+%F %T') hook-once: the hook is not in $RCS: left in Kobo" >> "$LOG"
		cp "$LOG" "$SEEN" 2>/dev/null
		sync
	fi
) </dev/null >/dev/null 2>&1 &
exit 0
