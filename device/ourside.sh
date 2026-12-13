#!/bin/sh
# ourside.sh — Boot straight into CyberSlate (Phase 1: no Java framework, no KPPMainApp) on Kindle Basic 2024.
#
#   ourside.sh on             install /etc/upstart/rossini-ourside.conf (replaces nothing of Amazon's; reversible)
#   ourside.sh off            remove /etc/upstart/rossini-ourside.conf, clear arming flag, stop guard
#   ourside.sh status         print installed/active/arming/kaf/guard status (exit 0 if installed, 1 if not)
#   ourside.sh boot [JOB]     Upstart `starting lab126_gui` / `starting framework` hook (MUST stay instant)
#   ourside.sh launch         detached boot runner: clear splash, start rossini-kaf + watch + Apps + guard
#   ourside.sh guard          runtime heartbeat watchdog: relaunch on crash, fall back to stock Kindle on stall/loop
#   ourside.sh kindle         start Amazon's Kindle UI on demand (from Settings › Kindle)
#   ourside.sh reclaim        stop Amazon's UI cleanly when returning from Settings › Kindle to CyberSlate
#   ourside.sh watch-restart  restart detached `rossini watch` (used by deploy-rossini.sh while lab126_gui is stopped)
#   ourside.sh fallback [WHY] restore stock Amazon Kindle UI immediately
#
# Safety contract (boot-once failsafe):
#   1. Before holding back lab126_gui, `boot` writes persistent /var/local/rossini/boot-arming (+ sync) and RAM
#      /tmp/rossini-ourside-armed.
#   2. `rossini` unlinks boot-arming ONLY after drawing a frame AND handling the first real user touch/key/button.
#   3. If a reboot happens before boot-arming is cleared (e.g. 40 s power-button reset), RAM ourside-armed is gone
#      while boot-arming remains: `boot` clears boot-arming, touches /tmp/rossini-boot-fallback, and stands completely
#      aside (stock Amazon UI boots, and rossini-watch also stands aside — nothing of ours runs).
#   4. Additional escape hatches checked before holding anything back:
#      /tmp/rossini-kindle-chosen, /mnt/us/rossini/KINDLE, /mnt/us/emergency.sh, or missing binaries.

DIR=${KAPPS_DIR:-/mnt/us/rossini}
HOME_DIR=${KAPPS_HOME:-$DIR}
ETC_UPSTART=${ROSSINI_UPSTART_DIR:-/etc/upstart}
JOB=$ETC_UPSTART/rossini-ourside.conf
WATCH_JOB=$ETC_UPSTART/rossini-watch.conf
ARMING=${ROSSINI_BOOT_ARMING:-/var/local/rossini/boot-arming}
ARMED=${ROSSINI_OURSIDE_ARMED:-/tmp/rossini-ourside-armed}
FALLBACK=${ROSSINI_BOOT_FALLBACK:-/tmp/rossini-boot-fallback}
CHOSEN=${ROSSINI_KINDLE_CHOSEN:-/tmp/rossini-kindle-chosen}
KINDLE_SIDE=${ROSSINI_KINDLE_SIDE:-/tmp/rossini-kindle-side}
KINDLE_FILE=${ROSSINI_KINDLE_FILE:-/mnt/us/rossini/KINDLE}
EMERGENCY=${ROSSINI_EMERGENCY_FILE:-/mnt/us/emergency.sh}
HEARTBEAT=${ROSSINI_HEARTBEAT:-/tmp/rossini-heartbeat}
GUARD_PID=${ROSSINI_GUARD_PID:-/tmp/rossini-guard.pid}
KAF_PID=${ROSSINI_KAF_PID:-/tmp/rossini-kaf.pid}
APP_PID=${ROSSINI_APP_PID:-/tmp/rossini-app.pid}
WPID=${ROSSINI_WATCH_PID:-/tmp/rossini-watch.pid}
DEPLOY_DIR=${ROSSINI_DEPLOY_DIR:-$DIR/.deploy}
KPP_STARTED=${ROSSINI_KPP_STARTED:-/tmp/kppmainapp_started}
SPLASH_STARTED=${ROSSINI_SPLASH_STARTED:-/var/local/decanter/KPP_SPLASH_STARTED}
CPU_GOV=${ROSSINI_CPU_GOV:-/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor}
LOG=${ROSSINI_OURSIDE_LOG:-$HOME_DIR/logs/ourside.txt}
GUARD_POLL=${ROSSINI_GUARD_POLL:-15}
GUARD_STALL=${ROSSINI_GUARD_STALL:-180}
GUARD_MAX_CRASH=${ROSSINI_GUARD_MAX_CRASH:-3}
RECLAIM_DELAY=${ROSSINI_RECLAIM_DELAY:-2}

note() {
	mkdir -p "$(dirname "$LOG")" 2>/dev/null
	echo "$(date '+%F %T') $1" >> "$LOG" 2>/dev/null || true
}
say() { echo "$1"; note "$1"; }
rootfs_rw() { mntroot rw; }
rootfs_ro() { sync; mntroot ro; }

detach() {
	if command -v setsid >/dev/null 2>&1; then
		setsid "$@" </dev/null >>"$LOG" 2>&1 &
	else
		"$@" </dev/null >>"$LOG" 2>&1 &
	fi
}

sleep_half() {
	if command -v usleep >/dev/null 2>&1; then
		usleep 500000
	else
		sleep 1
	fi
}

pid_cmdline() {
	if [ -r "/proc/$1/cmdline" ]; then
		tr '\0' ' ' < "/proc/$1/cmdline" 2>/dev/null
	else
		ps -p "$1" -o args= 2>/dev/null
	fi
}

pid_matches() {
	p=$1 pat=$2
	[ -n "$p" ] && kill -0 "$p" 2>/dev/null && pid_cmdline "$p" | grep -q "$pat"
}

app_alive() {
	[ -f "$APP_PID" ] || return 1
	p=$(cat "$APP_PID" 2>/dev/null)
	pid_matches "$p" 'rossini'
}

kaf_alive() {
	if [ -f "$KAF_PID" ]; then
		p=$(cat "$KAF_PID" 2>/dev/null)
		[ -n "$p" ] && kill -0 "$p" 2>/dev/null && return 0
	fi
	command -v pidof >/dev/null 2>&1 && [ -n "$(pidof rossini-kaf 2>/dev/null)" ]
}

stop_kaf() {
	pids=""
	if [ -f "$KAF_PID" ]; then
		p=$(cat "$KAF_PID" 2>/dev/null)
		[ -n "$p" ] && pids="$p"
		rm -f "$KAF_PID"
	fi
	if command -v pidof >/dev/null 2>&1; then
		for p in $(pidof rossini-kaf 2>/dev/null); do
			case " $pids " in *" $p "*) ;; *) pids="$pids $p" ;; esac
		done
	fi
	[ -z "$pids" ] && return 0
	for p in $pids; do kill "$p" 2>/dev/null || true; done
	max=10
	command -v usleep >/dev/null 2>&1 || max=3
	i=0
	while [ $i -lt $max ]; do
		alive=0
		for p in $pids; do kill -0 "$p" 2>/dev/null && alive=1; done
		[ $alive = 0 ] && return 0
		sleep_half
		i=$((i + 1))
	done
	for p in $pids; do kill -9 "$p" 2>/dev/null || true; done
}

start_kaf() {
	kaf_alive && return 0
	[ -x "$DIR/bin/rossini-kaf" ] || { note "kaf: $DIR/bin/rossini-kaf missing"; return 1; }
	detach "$DIR/bin/rossini-kaf"
	echo $! > "$KAF_PID"
	note "kaf: started (pid $!)"
}

stop_guard() {
	[ -f "$GUARD_PID" ] || return 0
	p=$(cat "$GUARD_PID" 2>/dev/null)
	rm -f "$GUARD_PID"
	[ -n "$p" ] && [ "$p" != "$$" ] && kill "$p" 2>/dev/null || true
}

stop_detached_watch() {
	[ -f "$WPID" ] || return 0
	p=$(cat "$WPID" 2>/dev/null)
	rm -f "$WPID"
	[ -n "$p" ] && kill "$p" 2>/dev/null || true
}

start_watch() {
	if [ -f "$WPID" ]; then
		p=$(cat "$WPID" 2>/dev/null)
		if [ -n "$p" ] && kill -0 "$p" 2>/dev/null; then return 0; fi
	fi
	[ -x "$DIR/bin/rossini" ] || return 1
	detach "$DIR/bin/rossini" watch
	echo $! > "$WPID"
	note "watch: started detached (pid $!)"
}

amazon_down() {
	initctl status lab126_gui 2>/dev/null | grep -q 'stop/waiting' &&
	initctl status framework 2>/dev/null | grep -q 'stop/waiting'
}

stop_early_amazon_ui() {
	lipc-set-prop com.lab126.bootactions stop 1 2>/dev/null || true
	rm -f "$SPLASH_STARTED" 2>/dev/null || true
	initctl stop kb 2>/dev/null || true
	initctl stop statusbar 2>/dev/null || true
}

clear_boot_splash() {
	lipc-send-event -r 5 com.lab126.hal bootSplashCleanup 2>/dev/null || true
	send-broadcast com.lab126.hal com.lab126.hal:bootSplashCleanup 2>/dev/null || true
	lipc-set-prop com.lab126.blanket unload -s splash 2>/dev/null || true
}

set_ondemand() {
	# system.conf sets performance for boot; home_wait.conf waits 180 s for KPPMainApp before switching back.
	[ -w "$CPU_GOV" ] && echo ondemand > "$CPU_GOV" 2>/dev/null || true
}

do_fallback() {
	why=${1:-requested}
	note "fallback: $why — restoring stock Kindle UI"
	: > "$CHOSEN"
	stop_guard
	stop_kaf
	[ -f "$WATCH_JOB" ] && stop_detached_watch
	initctl start lab126_gui >>"$LOG" 2>&1 || true
}

patch_watch_job_if_needed() {
	# Ensure rossini-watch.conf honors /tmp/rossini-boot-fallback and /mnt/us/rossini/KINDLE so recovery boots run zero CyberSlate daemons.
	[ -f "$WATCH_JOB" ] || return 0
	grep -q 'rossini/KINDLE' "$WATCH_JOB" 2>/dev/null && return 0
	cat > "$WATCH_JOB" <<-'EOF'
	# The Kindle Basic 2024's gesture watcher: swipe up from the bottom edge opens our apps.
	# Installed by /mnt/us/rossini/autostart.sh on; `autostart.sh off` removes this file.
	description "rossini watch: bottom-edge swipe opens our apps"
	start on started lab126_gui
	stop on stopping lab126_gui
	respawn
	respawn limit 5 300
	normal exit 0
	script
		export PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin
		[ -f /tmp/rossini-boot-fallback ] || [ -f /mnt/us/rossini/KINDLE ] && exit 0
		# the storage (/mnt/us, a FUSE layer) may still be mounting: wait up to 60 s
		i=0
		while [ ! -x /mnt/us/rossini/bin/rossini ] && [ $i -lt 60 ]; do sleep 1; i=$((i + 1)); done
		[ -x /mnt/us/rossini/bin/rossini ] || exit 0
		echo $$ > /tmp/rossini-watch.pid
		exec /mnt/us/rossini/bin/rossini watch
	end script
	EOF
}

case "$1" in
on)
	if [ ! -x "$DIR/bin/rossini" ] || [ ! -x "$DIR/bin/rossini-kaf" ]; then
		say "on: refused (missing $DIR/bin/rossini or $DIR/bin/rossini-kaf)"
		exit 1
	fi
	rootfs_rw || { say "on: couldn't remount / read-write"; exit 1; }
	trap rootfs_ro EXIT
	mkdir -p "$ETC_UPSTART"
	cat > "$JOB" <<-'EOF'
	# Boot straight into CyberSlate (no Java framework, no KPPMainApp) with boot-once failsafe.
	# Installed by /mnt/us/rossini/ourside.sh on; `ourside.sh off` removes this file.
	description "rossini ourside: hold back Amazon UI with boot-once fallback"
	start on starting lab126_gui or starting framework
	task
	script
		export PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin
		[ -x /mnt/us/rossini/ourside.sh ] || exit 0
		exec /bin/sh /mnt/us/rossini/ourside.sh boot "${JOB:-lab126_gui}"
	end script
	EOF
	patch_watch_job_if_needed
	rootfs_ro
	trap - EXIT
	initctl reload-configuration 2>/dev/null || true
	say "on: $JOB installed"
	;;

off)
	stop_guard
	rootfs_rw || { say "off: couldn't remount / read-write"; exit 1; }
	trap rootfs_ro EXIT
	rm -f "$JOB"
	rootfs_ro
	trap - EXIT
	rm -f "$ARMING"
	sync
	initctl reload-configuration 2>/dev/null || true
	say "off: $JOB removed"
	;;

status)
	[ -f "$JOB" ] && echo "installed: $JOB" || echo "not installed"
	[ -f "$ARMED" ] && echo "armed-this-boot: yes" || echo "armed-this-boot: no"
	[ -f "$ARMING" ] && echo "boot-arming: present ($ARMING)" || echo "boot-arming: clear"
	[ -f "$FALLBACK" ] && echo "boot-fallback: yes" || echo "boot-fallback: no"
	[ -f "$CHOSEN" ] && echo "kindle-chosen: yes" || echo "kindle-chosen: no"
	kaf_alive && echo "rossini-kaf: running" || echo "rossini-kaf: stopped"
	echo "lab126_gui: $(initctl status lab126_gui 2>/dev/null || echo unknown)"
	echo "framework: $(initctl status framework 2>/dev/null || echo unknown)"
	[ -f "$JOB" ]
	;;

boot)
	# Runs inside Upstart `starting lab126_gui` / `starting framework`: MUST return immediately (no loops/sleeps).
	TARGET=${2:-lab126_gui}
	[ -f "$FALLBACK" ] && exit 0
	if [ ! -f "$ARMED" ] && [ -f "$ARMING" ]; then
		rm -f "$ARMING"
		sync
		: > "$FALLBACK"
		note "boot ($TARGET): boot-once failsafe triggered (previous boot unconfirmed) — standing aside for stock Kindle UI"
		exit 0
	fi
	if [ -f "$CHOSEN" ]; then
		note "boot ($TARGET): kindle chosen in this power cycle — standing aside"
		exit 0
	fi
	if [ -f "$KINDLE_FILE" ]; then
		: > "$FALLBACK"
		note "boot ($TARGET): $KINDLE_FILE present — standing aside for stock Kindle UI"
		exit 0
	fi
	if [ -f "$EMERGENCY" ]; then
		: > "$FALLBACK"
		note "boot ($TARGET): $EMERGENCY present — standing aside so kmc runs it"
		exit 0
	fi
	if [ ! -x "$DIR/bin/rossini" ] || [ ! -x "$DIR/bin/rossini-kaf" ]; then
		: > "$FALLBACK"
		note "boot ($TARGET): binaries missing ($DIR/bin) — standing aside for stock Kindle UI"
		exit 0
	fi
	if [ -f "$ARMED" ]; then
		initctl stop --no-wait "$TARGET" 2>/dev/null || true
		note "boot ($TARGET): held back (already armed this boot)"
		exit 0
	fi
	mkdir -p "$(dirname "$ARMING")" 2>/dev/null || true
	if ! date '+%F %T' > "$ARMING" 2>/dev/null; then
		note "boot ($TARGET): couldn't write $ARMING — standing aside for stock Kindle UI"
		exit 0
	fi
	sync
	: > "$ARMED"
	initctl stop --no-wait "$TARGET" 2>/dev/null || true
	note "boot ($TARGET): armed ($ARMING written), held back $TARGET, spawning launcher"
	detach /bin/sh "$DIR/ourside.sh" launch
	exit 0
	;;

launch)
	note "launch: waiting for lab126_gui and framework to reach stop/waiting"
	i=0
	while [ $i -lt 20 ]; do
		amazon_down && break
		sleep_half
		i=$((i + 1))
	done
	stop_early_amazon_ui
	clear_boot_splash
	start_kaf
	start_watch
	rm -f "$KINDLE_SIDE" "$CHOSEN"
	note "launch: opening CyberSlate Apps"
	/bin/sh "$DIR/launch.sh" apps checked >>"$LOG" 2>&1 || true
	set_ondemand
	detach /bin/sh "$DIR/ourside.sh" guard
	;;

guard)
	stop_guard
	echo $$ > "$GUARD_PID"
	trap 'rm -f "$GUARD_PID"' EXIT
	note "guard: watching heartbeat ($HEARTBEAT, poll=${GUARD_POLL}s, stall=${GUARD_STALL}s, max_crash=${GUARD_MAX_CRASH})"
	last_hb=$(cat "$HEARTBEAT" 2>/dev/null || true)
	stalled=0
	crashes=0
	# Initial startup grace window before requiring heartbeat movement
	sleep "$GUARD_POLL"
	while :; do
		if [ -f "$CHOSEN" ] || initctl status lab126_gui 2>/dev/null | grep -q 'start/running'; then
			note "guard: Amazon UI active or requested — exiting"
			exit 0
		fi
		if [ -d "$DEPLOY_DIR" ]; then
			sleep "$GUARD_POLL"
			continue
		fi
		st=$(lipc-get-prop -s com.lab126.powerd state 2>/dev/null || true)
		if [ -n "$st" ] && [ "$st" != active ]; then
			stalled=0
			sleep "$GUARD_POLL"
			continue
		fi
		if amazon_down; then
			kaf_alive || start_kaf
		fi
		if ! app_alive; then
			if [ -f "$CHOSEN" ]; then
				sleep "$GUARD_POLL"
				continue
			fi
			crashes=$((crashes + 1))
			note "guard: CyberSlate app not running (crash $crashes/$GUARD_MAX_CRASH)"
			if [ "$crashes" -gt "$GUARD_MAX_CRASH" ]; then
				do_fallback "app crashed $crashes times in a row"
				exit 0
			fi
			/bin/sh "$DIR/launch.sh" apps checked >>"$LOG" 2>&1 || true
		else
			hb=$(cat "$HEARTBEAT" 2>/dev/null || true)
			if [ -n "$hb" ] && [ "$hb" != "$last_hb" ]; then
				last_hb="$hb"
				stalled=0
				crashes=0
			else
				stalled=$((stalled + GUARD_POLL))
				if [ "$stalled" -ge "$GUARD_STALL" ]; then
					p=$(cat "$APP_PID" 2>/dev/null)
					if [ -n "$p" ] && kill -0 "$p" 2>/dev/null; then
						kill "$p" 2>/dev/null || true
						sleep 2
						kill -9 "$p" 2>/dev/null || true
					fi
					do_fallback "heartbeat stalled ${stalled}s while awake"
					exit 0
				fi
			fi
		fi
		sleep "$GUARD_POLL"
	done
	;;

kindle)
	note "kindle: starting Amazon Kindle UI on demand"
	: > "$CHOSEN"
	stop_guard
	stop_kaf
	[ -f "$WATCH_JOB" ] && stop_detached_watch
	initctl start lab126_gui >>"$LOG" 2>&1 || true
	;;

reclaim)
	note "reclaim: returning from Kindle — stopping Amazon UI cleanly"
	[ "$RECLAIM_DELAY" -gt 0 ] 2>/dev/null && sleep "$RECLAIM_DELAY"
	rm -f "$CHOSEN" "$KINDLE_SIDE" "$KPP_STARTED"
	initctl stop lab126_gui >>"$LOG" 2>&1 || true
	i=0
	while [ $i -lt 30 ]; do
		amazon_down && break
		sleep_half
		i=$((i + 1))
	done
	stop_early_amazon_ui
	: > "$ARMED"
	start_kaf
	start_watch
	detach /bin/sh "$DIR/ourside.sh" guard
	note "reclaim: Amazon UI stopped; rossini-kaf + watch + guard active"
	;;

watch-restart)
	stop_detached_watch
	sleep 1
	start_watch
	;;

fallback)
	shift
	do_fallback "${*:-manual fallback}"
	;;

*)
	echo "usage: ourside.sh on|off|status|boot [JOB]|launch|guard|kindle|reclaim|watch-restart|fallback [WHY]"
	exit 2
	;;
esac
