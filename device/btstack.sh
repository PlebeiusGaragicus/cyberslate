#!/bin/sh
# btstack.sh start|stop|step|status: the CyberSlate's Bluetooth stack on the Kindle Basic 2024.
#
# Runs Amazon's btmanagerd with cyberslate-hfp.so preloaded (Hands-Free so a headset's mic works; wideband when
# the headset supports it, or narrowband if config/btstack.conf sets `wide=0`) and rossini_sco.ko loaded
# (/dev/rossini_sco, the call audio). Everything else (A2DP, keyboards, Bitchat's BLE) is Amazon's own code,
# unchanged. Nothing on the root filesystem changes, so a restart always brings Amazon's stock stack back.
#
#   start   (the watcher runs it as the CyberSlate starts, when Settings › Bluetooth › Headset mic is on): the module
#           loaded, Amazon's btmanagerd stopped, ours started (Bluetooth drops ~5 s; the headphones reconnect by
#           themselves), acsbtfd restarted to find it and put in step with it (in_step), Hands-Free switched on. A
#           guard watches ours: if it ends without a `stop`, it is started again (Amazon's instead when it had run
#           under 5 minutes). Nothing to do when ours already runs.
#   stop    ours ended (TERM, KILL after 2 s), Amazon's started, acsbtfd restarted. The module stays (unused).
#   step    acsbtfd put in step with btmanagerd when it says no headphones are connected and one is (in_step below)
#   status  which btmanagerd runs, and the headset's Hands-Free state
# Log: /mnt/us/cyberslate/logs/btstack.txt. cyberslate-hfp's own lines: /tmp/cyberslate/hfp.log.
DIR=${CYBERSLATE_DIR:-/mnt/us/cyberslate}
LOG=$DIR/logs/btstack.txt
PIDF=/tmp/cyberslate/hfp.pid
STOPPING=/tmp/cyberslate/hfp.stopping
CMD=/tmp/cyberslate/hfp.cmd
BTD_SOCK=${CYBERSLATE_BTD_SOCK:-/var/run/cyberslate/btd.sock}
mkdir -p -m 1777 /tmp/cyberslate 2>/dev/null || true
mkdir -p /var/run/cyberslate 2>/dev/null || true
if [ -S "$BTD_SOCK" ]; then
	[ "$1" = status ] && echo "cyberslate-btd"
	exit 0
fi
note() { echo "$(date '+%F %T') $*" >> "$LOG"; echo "$*"; }
ours() { p=$(cat $PIDF 2>/dev/null); [ -n "$p" ] && [ -d /proc/$p ] && grep -q btmanagerd /proc/$p/comm 2>/dev/null; }
# Restart acsbtfd while preserving powerd's preventScreenSaver: acsbtfd's upstart post-stop runs
# `preventScreenSaver 0` (/etc/upstart/acsbtfd.conf), which would otherwise clear the CyberSlate's power-button
# hold (shell.c powerkey_take) and SSH's keep-awake, making the next power-button press put the Kindle to sleep.
fd_restart() {
	if [ -S /var/run/cyberslate/powerd.sock ]; then
		restart acsbtfd > /dev/null 2>&1 || start acsbtfd > /dev/null 2>&1
		return
	fi
	h=$(lipc-get-prop com.lab126.powerd preventScreenSaver 2>/dev/null)
	restart acsbtfd > /dev/null 2>&1 || start acsbtfd > /dev/null 2>&1
	[ "$h" = 1 ] && lipc-set-prop com.lab126.powerd preventScreenSaver 1
}
# Put acsbtfd back in step with btmanagerd. If acsbtfd starts after a headset has already reconnected (for example,
# a headset reconnecting 1 s after btmanagerd starts, before acsbtfd restarts), acsbtfd misses the connection event
# and never queries current connections: BTstate stays 1 while A2DP is up, players report "No headphones connected",
# and ListPaired (which queries btmanagerd) shows connected. When an audio device (checked via DevClass in
# bt_config.conf, since keyboards connect without BTstate 2) is connected while BTstate != 2, Disconnect + Connect
# puts them back in step. Serialized with a lock across `start`, `stop`, and `step` (called by audio_shared.h).
P=com.lab126.btfd
audio_here() {	# the address of an audio device ListPaired says is connected
	for a in $(lipc-hash-prop $P ListPaired 2>/dev/null < /dev/null | grep -B1 'is_connected = (1)' |
		sed -n 's/.*bd_address = "\(.*\)".*/\1/p'); do
		cod=$(awk -v a="[$a]" 'tolower($0) == tolower(a) { f = 1; next } /^\[/ { f = 0 } f && /^DevClass/ { print $3 }' \
			/var/local/zbluetooth/bt_config.conf 2>/dev/null)
		[ -n "$cod" ] && [ $(( (cod >> 8) & 31 )) = 4 ] && { echo "$a"; return 0; }
	done
	return 1
}
# Address of a headset still connected for calls (HFP) after Amazon's acsbtfd drops A2DP following 20 minutes idle
# (BTstate is 1 and ListPaired says disconnected, so mic/dictation works while playback fails).
hfp_here() {
	ours || return 1
	[ -r /tmp/cyberslate/hfp.state ] || return 1
	awk -F= '$1 == "calls" { c = $2 } $1 == "addr" { a = $2 }
		END { if (c == 1 && length(a) == 17 && a ~ /^[0-9A-Fa-f][0-9A-Fa-f]:[0-9A-Fa-f][0-9A-Fa-f]:[0-9A-Fa-f][0-9A-Fa-f]:[0-9A-Fa-f][0-9A-Fa-f]:[0-9A-Fa-f][0-9A-Fa-f]:[0-9A-Fa-f][0-9A-Fa-f]$/) print a }' \
		/tmp/cyberslate/hfp.state 2>/dev/null
}
in_step() {
	# If acsbtfd stopped (e.g. normal exit 0 when btmanagerd restarted), bring it back first
	status acsbtfd 2>/dev/null | grep -q 'start/running' || { start acsbtfd > /dev/null 2>&1; sleep 2; }
	[ "$(lipc-get-prop $P BTstate 2>/dev/null)" = 2 ] && return 0
	LOCK=/tmp/cyberslate/bt-step.lock
	j=0
	while ! mkdir $LOCK 2>/dev/null; do	# (another is at it: its end is ours; one left by a killed script: 30 s)
		sleep 1
		j=$((j + 1))
		[ $j -ge 30 ] && rmdir $LOCK 2>/dev/null
		[ -d $LOCK ] || { [ "$(lipc-get-prop $P BTstate 2>/dev/null)" = 2 ] && return 0; }
	done
	a=$(audio_here)
	if [ -n "$a" ] && [ "$(lipc-get-prop $P BTstate 2>/dev/null)" != 2 ]; then
		lipc-set-prop $P Disconnect "$a"
		sleep 3
		lipc-set-prop $P Connect "$a"
		j=0
		while [ $j -lt 10 ] && [ "$(lipc-get-prop $P BTstate 2>/dev/null)" != 2 ]; do sleep 1; j=$((j + 1)); done
		note "$1: acsbtfd didn't know the headset was connected: Disconnect, Connect → BTstate $(lipc-get-prop $P BTstate 2>/dev/null)"
	elif [ "$2" = wake ] && [ "$(lipc-get-prop $P BTstate 2>/dev/null)" = 1 ]; then
		ha=$(hfp_here)
		if [ -n "$ha" ]; then
			M=/var/log/messages
			n=$(grep -c 'No Profiles To Connect' "$M" 2>/dev/null || echo 0)
			lipc-set-prop $P Connect "$ha"
			j=0
			retried=0
			while [ $j -lt 8 ] && [ "$(lipc-get-prop $P BTstate 2>/dev/null)" != 2 ]; do
				sleep 1
				j=$((j + 1))
				if [ $j = 2 ] && [ $retried = 0 ]; then
					n2=$(grep -c 'No Profiles To Connect' "$M" 2>/dev/null || echo 0)
					if [ "${n2:-0}" -gt "${n:-0}" ] 2>/dev/null; then
						retried=1
						lipc-set-prop $P Disconnect "$ha"
						sleep 2
						lipc-set-prop $P Connect "$ha"
					fi
				fi
			done
			note "$1: headset $ha was connected for calls (HFP) with A2DP idle: Connect → BTstate $(lipc-get-prop $P BTstate 2>/dev/null) (${j}s)"
		fi
	fi
	rmdir $LOCK 2>/dev/null
}

case "$1" in
start)
	if ours; then echo "ours runs ($(cat $PIDF))"; exit 0; fi
	mkdir -p "$DIR/logs"
	# the module loads at every boot (the watcher runs this): a load that crashed the kernel would crash every boot after
	# it. The marker is on /var/local (kept across a restart) while insmod runs; found here, that load never finished.
	GUARD=/var/local/cyberslate/sco-loading
	if ! lsmod | grep -q '^rossini_sco '; then
		if [ -e $GUARD ]; then
			note "start: the last load of rossini_sco.ko never finished (a crash?): not loaded again (rm $GUARD to try)"
		else
			mkdir -p /var/local/cyberslate && : > $GUARD && sync
			insmod "$DIR/bin/rossini_sco.ko" 2>> "$LOG" || note "start: rossini_sco.ko didn't load (the mic won't work)"
			rm -f $GUARD; sync
		fi
	fi
	[ -f "$DIR/bin/cyberslate-hfp.so" ] || { note "start: no $DIR/bin/cyberslate-hfp.so"; exit 1; }
	stop btmanagerd > /dev/null 2>&1
	sleep 1
	pkill -x btmanagerd
	sleep 1
	rm -f /var/run/cyberslate/a2dp.pcm "$STOPPING"
	: > /tmp/cyberslate/hfp.log
	# wideband (mSBC, 16 kHz) with a headset that has it, unless config/btstack.conf says wide=0: cyberslate-hfp.so looks
	# for this file as Hands-Free registers
	if grep -q '^wide=0' "$DIR/config/btstack.conf" 2>/dev/null; then rm -f /tmp/cyberslate/hfp.wbs
	else : > /tmp/cyberslate/hfp.wbs; fi
	(. /etc/upstart/env 2>/dev/null
	 # Discard stdout, matching /etc/upstart/btmanagerd.conf (`2>> $STDERR` only): with `-f`, btmanagerd dumps a
	 # 1836-byte hex struct twice a second during audio playback (~56 MB/h), which fills the 64 MB /var tmpfs.
	 setsid env LD_PRELOAD="$DIR/bin/cyberslate-hfp.so" nice -n -10 btmanagerd -f > /dev/null 2>> /tmp/btmanagerd.err < /dev/null &
	 echo $! > $PIDF)
	sleep 3
	if ! ours; then
		note "start: ours didn't stay up; Amazon's again"
		rm -f $PIDF
		start btmanagerd > /dev/null 2>&1
		exit 1
	fi
	# the guard: when ours ends without a stop (a crash, a kill), ours is started again if it had run 5 minutes
	# (the microphone stays), else Amazon's (one that keeps ending must not loop); acsbtfd is put in step either way
	# (and its error file kept under 2 MB, looked at once in two minutes: whatever it writes there, /var stays free)
	setsid sh -c "t0=\$(date +%s); n=0; while [ -d /proc/$(cat $PIDF) ]; do sleep 2; n=\$((n + 1))
			if [ \$((n % 5)) = 0 ]; then
				status acsbtfd 2>/dev/null | grep -q 'start/running' || start acsbtfd > /dev/null 2>&1
			fi
			if [ \$n -ge 60 ]; then n=0
				[ \"\$(wc -c < /tmp/btmanagerd.err 2>/dev/null || echo 0)\" -gt 2000000 ] && : > /tmp/btmanagerd.err
			fi; done
		if [ -f $STOPPING ]; then rm -f $STOPPING; exit 0; fi
		rm -f $PIDF
		if [ \$((\$(date +%s) - t0)) -ge 300 ]; then
			echo \"\$(date '+%F %T') ours ended by itself after \$((\$(date +%s) - t0)) s: started again\" >> '$LOG'
			exec sh '$DIR/btstack.sh' start
		fi
		echo \"\$(date '+%F %T') ours ended by itself after \$((\$(date +%s) - t0)) s: Amazon's again\" >> '$LOG'
		start btmanagerd; sleep 2; sh '$DIR/btstack.sh' acsbtfd; sleep 10; sh '$DIR/btstack.sh' step" \
		> /dev/null 2>&1 < /dev/null &
	fd_restart
	# Hands-Free on once the stack is up (its HAL takes a few seconds); the FIFO never blocks: O_NONBLOCK via a timeout
	i=0
	while [ $i -lt 10 ]; do
		sleep 1
		i=$((i + 1))
		[ "$(lipc-get-prop com.lab126.btfd BTstate 2>/dev/null)" = 2 ] && break
	done
	sleep 2
	# (the stack's library is loaded a few seconds into btmanagerd's start: an init before that finds no Hands-Free
	# interface, so it is asked until the shim says "init 0")
	i=0
	while [ $i -lt 6 ]; do
		timeout 3 sh -c "echo init > $CMD"
		sleep 1
		grep -q ' init 0$\| err init: already' /tmp/cyberslate/hfp.log 2>/dev/null && break
		i=$((i + 1))
		sleep 2
	done
	[ $i -lt 6 ] || note "start: cyberslate-hfp didn't take init (no microphone): $(grep ' err init' /tmp/cyberslate/hfp.log | tail -1)"
	in_step start wake
	# Lock audiomgrd digital gain to step 5 -> OutputStreamVolume=50 (table[125] = 0.8912x / -1.00 dB, 0% clipping;
	# note set takes 1..8 and clamps >7 to 80 = +14.0 dB hard clipping)
	lipc-set-prop -i com.lab126.audiomgrd speakerVolume 5 >/dev/null 2>&1 || true
	note "start: ours runs ($(cat $PIDF)), Hands-Free on"
	;;
stop)
	if ! ours; then echo "Amazon's runs"; exit 0; fi
	p=$(cat $PIDF)
	touch $STOPPING
	kill "$p" 2> /dev/null
	sleep 2
	[ -d /proc/$p ] && kill -9 "$p" 2> /dev/null && sleep 1
	rm -f $PIDF /var/run/cyberslate/a2dp.pcm
	status btmanagerd | grep -q running || start btmanagerd > /dev/null 2>&1
	sleep 2
	fd_restart
	i=0
	while [ $i -lt 10 ]; do
		sleep 1
		i=$((i + 1))
		[ "$(lipc-get-prop com.lab126.btfd BTstate 2>/dev/null)" = 2 ] && break
	done
	in_step stop wake
	note "stop: Amazon's runs again"
	;;
step)
	in_step step "$2"
	;;
acsbtfd)	# (the guard's: acsbtfd restarted, powerd's hold kept)
	fd_restart
	;;
status)
	if ours; then
		echo "ours ($(cat $PIDF))"
		grep -E ' conn [0-9] | audio [0-9] ' /tmp/cyberslate/hfp.log 2>/dev/null | tail -2
	else
		echo "Amazon's ($(pidof btmanagerd))"
	fi
	lsmod | grep -q '^rossini_sco ' && echo "rossini_sco loaded"
	;;
*)
	echo "usage: btstack.sh start|stop|step|status" >&2
	exit 2
	;;
esac
