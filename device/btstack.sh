#!/bin/sh
# btstack.sh start|stop|step|status: the CyberSlate's own Bluetooth stack on the Kindle Basic 2024 (2026-11-28; the user:
# "I'd like cyberslate to use our own custom bluetooth stack instead of switching whenever an app needs it").
#
# Ours is Amazon's btmanagerd with rossini-hfp.so preloaded (Hands-Free, so a headset's mic works: docs/plan-bt-mic.md;
# wideband with a headset that has it, since 2026-11-30: config/btstack.conf `wide=0` keeps every call narrowband)
# and rossini_sco.ko loaded (/dev/rossini_sco, the call audio). Everything else (A2DP, keyboards, Bitchat's BLE) is
# Amazon's own code, unchanged. Nothing on the root filesystem changes, so a restart always brings Amazon's back.
#
#   start   (the watcher runs it as the CyberSlate starts, when Settings › Bluetooth › Headset mic is on): the module
#           loaded, Amazon's btmanagerd stopped, ours started (Bluetooth drops ~5 s; the headphones reconnect by
#           themselves), acsbtfd restarted to find it and put in step with it (in_step), Hands-Free switched on. A
#           guard watches ours: if it ends without a `stop`, it is started again (Amazon's instead when it had run
#           under 5 minutes). Nothing to do when ours already runs.
#   stop    ours ended (TERM, KILL after 2 s), Amazon's started, acsbtfd restarted. The module stays (unused).
#   step    acsbtfd put in step with btmanagerd when it says no headphones are connected and one is (in_step below)
#   status  which btmanagerd runs, and the headset's Hands-Free state
# Log: /mnt/us/rossini/logs/btstack.txt. rossini-hfp's own lines: /var/tmp/rossini-hfp.log.
DIR=${KAPPS_DIR:-/mnt/us/rossini}
LOG=$DIR/logs/btstack.txt
PIDF=/var/tmp/rossini-hfp.pid
STOPPING=/var/tmp/rossini-hfp.stopping
CMD=/var/tmp/rossini-hfp.cmd
note() { echo "$(date '+%F %T') $*" >> "$LOG"; echo "$*"; }
ours() { p=$(cat $PIDF 2>/dev/null); [ -n "$p" ] && [ -d /proc/$p ] && grep -q btmanagerd /proc/$p/comm 2>/dev/null; }
# acsbtfd restarted, powerd's preventScreenSaver as it was: acsbtfd's upstart job ends with `preventScreenSaver 0`
# (/etc/upstart/acsbtfd.conf, post-stop), which is the CyberSlate's hold on the power button (shell.c powerkey_take)
# and SSH's keep-awake: after a restart here the next press of the button was powerd's and the Kindle slept (the
# user, 2026-11-30: "A single press of the power button will sometimes go straight to sleep"; three times that day,
# each some minutes after a start of ours)
fd_restart() {
	h=$(lipc-get-prop com.lab126.powerd preventScreenSaver 2>/dev/null)
	restart acsbtfd > /dev/null 2>&1
	[ "$h" = 1 ] && lipc-set-prop com.lab126.powerd preventScreenSaver 1
}
# acsbtfd out of step. One started after the headset is already back never hears of it (it waits for a connection's
# event and doesn't ask who is connected): BTstate stays 1 with the headset on A2DP, every player says "No headphones
# connected" and the Bluetooth list (ListPaired asks btmanagerd itself) says connected. 2026-11-30: the OpenRun is
# back 1 s after btmanagerd starts, before the restart of acsbtfd 3 s in ("a bug since we added mic support", the
# user). An audio device (its DevClass in bt_config.conf: keyboards are connected without BTstate 2, rightly)
# connected with BTstate not 2 is that: Disconnect and Connect, as the app's Connect button does, puts them in step.
# One at a time (a lock; a second caller waits for the first to end): `start`, `stop`, and `step`, which a player
# runs before it says "No headphones" (audio_shared.h).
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
# A headset connected for calls (HFP) in our stack while Amazon's acsbtfd dropped A2DP after 20 minutes idle
# (ticket #224, 2026-12-10: BTstate is 1, ListPaired says not connected, dictation works, playback failed).
hfp_here() {
	ours || return 1
	[ -r /var/tmp/rossini-hfp.state ] || return 1
	awk -F= '$1 == "calls" { c = $2 } $1 == "addr" { a = $2 }
		END { if (c == 1 && length(a) == 17 && a ~ /^[0-9A-Fa-f][0-9A-Fa-f]:[0-9A-Fa-f][0-9A-Fa-f]:[0-9A-Fa-f][0-9A-Fa-f]:[0-9A-Fa-f][0-9A-Fa-f]:[0-9A-Fa-f][0-9A-Fa-f]:[0-9A-Fa-f][0-9A-Fa-f]$/) print a }' \
		/var/tmp/rossini-hfp.state 2>/dev/null
}
in_step() {
	[ "$(lipc-get-prop $P BTstate 2>/dev/null)" = 2 ] && return 0
	LOCK=/var/tmp/rossini-bt-step.lock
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
	GUARD=/var/local/rossini/sco-loading
	if ! lsmod | grep -q '^rossini_sco '; then
		if [ -e $GUARD ]; then
			note "start: the last load of rossini_sco.ko never finished (a crash?): not loaded again (rm $GUARD to try)"
		else
			mkdir -p /var/local/rossini && : > $GUARD && sync
			insmod "$DIR/bin/rossini_sco.ko" 2>> "$LOG" || note "start: rossini_sco.ko didn't load (the mic won't work)"
			rm -f $GUARD; sync
		fi
	fi
	[ -f "$DIR/bin/rossini-hfp.so" ] || { note "start: no $DIR/bin/rossini-hfp.so"; exit 1; }
	stop btmanagerd > /dev/null 2>&1
	sleep 1
	pkill -x btmanagerd
	sleep 1
	rm -f /var/tmp/rossini-a2dp.pcm
	: > /var/tmp/rossini-hfp.log
	# wideband (mSBC, 16 kHz) with a headset that has it, unless config/btstack.conf says wide=0: rossini-hfp.so looks
	# for this file as Hands-Free registers
	if grep -q '^wide=0' "$DIR/config/btstack.conf" 2>/dev/null; then rm -f /var/tmp/rossini-hfp.wbs
	else : > /var/tmp/rossini-hfp.wbs; fi
	(. /etc/upstart/env 2>/dev/null
	 # (its stdout thrown away, as Amazon's own job does, /etc/upstart/btmanagerd.conf: `2>> $STDERR` only. With `-f`
	 # it prints a 1836-byte structure in hex twice a second while audio plays, 56 MB an hour: with stdout in the file
	 # too, /var (a 64 MB tmpfs: the syslog, /var/run, /tmp) was full within the hour, 2026-12-01)
	 setsid env LD_PRELOAD="$DIR/bin/rossini-hfp.so" nice -n -10 btmanagerd -f > /dev/null 2>> /tmp/btmanagerd.err < /dev/null &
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
		grep -q ' init 0$\| err init: already' /var/tmp/rossini-hfp.log 2>/dev/null && break
		i=$((i + 1))
		sleep 2
	done
	[ $i -lt 6 ] || note "start: rossini-hfp didn't take init (no microphone): $(grep ' err init' /var/tmp/rossini-hfp.log | tail -1)"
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
	rm -f $PIDF /var/tmp/rossini-a2dp.pcm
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
		grep -E ' conn [0-9] | audio [0-9] ' /var/tmp/rossini-hfp.log 2>/dev/null | tail -2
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
