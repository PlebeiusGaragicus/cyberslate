#!/bin/sh
# bt-keyboard.sh search|restore — finds Bluetooth keyboards for the Bluetooth app (cyberslate/src/app_bluetooth.c).
#
# Amazon's Bluedroid reports only audio devices to its clients (the inquiry handler drops every other class),
# so btfd's discovery never lists a keyboard. Bluedroid's HCI log (btsnoop) still records every
# inquiry result, so a search:
#   1. keeps a copy of /var/local/zbluetooth/bt_stack.conf (bt_stack.conf.cyberslate) and turns the log on, written to
#      /tmp/cyberslate/bt.snoop (RAM), then restarts btmanagerd (acsbtfd follows it; headphones drop and come back)
#   2. runs three rounds of discovery (~36 s); the app reads the log as it grows (inquiry results: address, class,
#      signal, a name if the keyboard sends one)
#   3. puts the copy back, deletes the log and restarts btmanagerd again: as Amazon ships it
# Step 3 also runs when the search is killed (the app's Pair ends it early) and from `restore` (the app runs it
# when the Bluetooth screen opens and a copy is still there: a search that was cut off by a crash or a reboot).
# Progress: one word in /tmp/cyberslate/btkbd.state (restarting, searching N, restoring, done). Log:
# /mnt/us/cyberslate/logs/bt-keyboard.txt. The app starts it with setsid and stops it with a kill of its process group
# (a TERM alone waits for the current sleep: ash runs the trap after it).

C=/var/local/zbluetooth/bt_stack.conf
B=$C.cyberslate
SNOOP=/tmp/cyberslate/bt.snoop
PIDF=/tmp/cyberslate/btkbd.pid
STATE=/tmp/cyberslate/btkbd.state
LOG=/mnt/us/cyberslate/logs/bt-keyboard.txt
P=com.lab126.btfd
mkdir -p -m 1777 /tmp/cyberslate 2>/dev/null || true

note() { echo "$(date '+%F %T') bt-keyboard: $1" >> "$LOG"; }
restart_bt() {   # btmanagerd, then acsbtfd (started on started btmanagerd); wait until btfd answers again
	stop acsbtfd > /dev/null 2>&1
	restart btmanagerd > /dev/null 2>&1 || start btmanagerd > /dev/null 2>&1
	i=0
	while [ $i -lt 20 ]; do
		sleep 1
		i=$((i + 1))
		s=$(lipc-get-prop $P BTstate 2> /dev/null)
		[ "$s" = 1 ] || [ "$s" = 2 ] && break
	done
	status acsbtfd 2> /dev/null | grep -q running || start acsbtfd > /dev/null 2>&1
	sleep 2
}
restore() {
	if [ -f $B ]; then
		echo restoring > $STATE
		cp -p $B $C && rm -f $B
		restart_bt
		note "Bluetooth's settings back as they were (the log off), restarted"
	fi
	rm -f $SNOOP
}

case "$1" in
search)
	if [ -f $PIDF ] && kill -0 "$(cat $PIDF)" 2> /dev/null; then exit 0; fi
	echo $$ > $PIDF
	trap 'lipc-set-prop $P DiscoverA2DP 0 2> /dev/null; restore; echo done > $STATE; rm -f $PIDF' EXIT
	trap 'exit 1' INT TERM HUP
	note "search: the log on, restarting Bluetooth"
	echo restarting > $STATE
	[ -f $B ] || cp -p $C $B || exit 1
	sed -i -e 's|^BtSnoopLogOutput=.*|BtSnoopLogOutput=true|' -e "s|^BtSnoopFileName=.*|BtSnoopFileName=$SNOOP|" $C
	rm -f $SNOOP
	restart_bt
	for n in 1 2 3; do
		echo "searching $n" > $STATE
		lipc-set-prop $P DiscoverA2DP 1
		sleep 12
	done
	note "search: done, $(wc -c < $SNOOP 2> /dev/null || echo 0) bytes of log"
	;;
restore)
	if [ -f $PIDF ] && kill -0 "$(cat $PIDF)" 2> /dev/null; then exit 0; fi
	restore
	rm -f $PIDF
	;;
*)
	echo "usage: bt-keyboard.sh search|restore"
	exit 2
	;;
esac
