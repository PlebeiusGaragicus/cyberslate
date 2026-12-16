#!/bin/sh
# ourside.sh — Boot straight into CyberSlate (pure-Linux: no Java, no KPPMainApp, no X11/blanket, no stock
# powerd, no stock wifid/cmd/tzd, and no Amazon telemetry/cloud daemons; uses standalone rossini-powerd,
# rossini-netd, and ROSSINI_EVDEV=1 direct /dev/fb0 & /dev/input/event1) on Basic 2024.
#
#   ourside.sh on             install /etc/upstart/rossini-ourside.conf (replaces nothing of Amazon's; reversible)
#   ourside.sh off            remove /etc/upstart/rossini-ourside.conf, clear arming flag, stop guard
#   ourside.sh status         print installed/active/arming/powerd/netd/x/guard status (exit 0 if installed, 1 if not)
#   ourside.sh boot [JOB]     Upstart `starting lab126_gui` / `starting framework` hook (MUST stay instant)
#   ourside.sh launch         detached boot runner: stop Amazon UI/powerd/net/telemetry, start rossini-powerd/netd + Apps + guard
#   ourside.sh guard          runtime heartbeat watchdog: relaunch on crash, fall back to stock Kindle on stall/loop
#   ourside.sh kindle         start Amazon's Kindle UI on demand (stops our daemons, restores stock net/deps/powerd/x/lab126_gui)
#   ourside.sh reclaim        stop Amazon's UI/powerd/net/telemetry cleanly when returning from Settings › Kindle
#   ourside.sh prune          stop idle Amazon telemetry/cloud/bloat jobs now (keeps Bluetooth and USB MTP untouched)
#   ourside.sh watch-restart  restart detached `rossini watch` (used by deploy-rossini.sh while lab126_gui is stopped)
#   ourside.sh powerd-restart restart standalone rossini-powerd preserving current frontlight
#   ourside.sh netd-restart   restart standalone rossini-netd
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
POWERD_PID=${ROSSINI_POWERD_PID:-/tmp/rossini-powerd.pid}
POWERD_SOCK=${ROSSINI_POWERD_SOCK:-/var/run/rossini-powerd.sock}
POWERD_LOG=${ROSSINI_POWERD_LOG:-$HOME_DIR/logs/rossini-powerd.txt}
NETD_PID=${ROSSINI_NETD_PID:-/tmp/rossini-netd.pid}
NETD_SOCK=${ROSSINI_NETD_SOCK:-/var/run/rossini-netd.sock}
NETD_LOG=${ROSSINI_NETD_LOG:-$HOME_DIR/logs/netd.txt}
BTD_PID=${ROSSINI_BTD_PID:-/tmp/rossini-btd.pid}
BTD_SOCK=${ROSSINI_BTD_SOCK:-/var/run/rossini-btd.sock}
BTD_PCM=${ROSSINI_BTD_PCM:-/var/tmp/rossini-a2dp.pcm}
BTD_DEV=${ROSSINI_BTD_DEV:-/dev/stpbt}
BTD_LOG=${ROSSINI_BTD_LOG:-$HOME_DIR/logs/btd.txt}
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
RECLAIM_DELAY=${ROSSINI_RECLAIM_DELAY:-0}
RECLAIM_LOCK=${ROSSINI_RECLAIM_LOCK:-/tmp/rossini-reclaim.lock}
SPLASH_FIFO=${ROSSINI_SPLASH_FIFO:-/tmp/rossini-splash.fifo}
SPLASH_PID=${ROSSINI_SPLASH_PID:-/tmp/rossini-splash.pid}
HFP_PID=${ROSSINI_HFP_PID:-/var/tmp/rossini-hfp.pid}
HFP_STOPPING=${ROSSINI_HFP_STOPPING:-/var/tmp/rossini-hfp.stopping}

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

splash_start() {
	[ "${ROSSINI_OURSIDE_NO_SPLASH:-0}" = 1 ] && return 0
	[ -x "$DIR/bin/rossini" ] || return 0
	splash_stop
	rm -f "$SPLASH_FIFO"
	KAPPS_DIR="$DIR" KAPPS_HOME="$HOME_DIR" "$DIR/bin/rossini" splash "$1" --fifo "$SPLASH_FIFO" >>"$LOG" 2>&1 </dev/null &
	echo $! > "$SPLASH_PID"
	i=0
	while [ ! -p "$SPLASH_FIFO" ] && [ $i -lt 30 ]; do
		kill -0 "$(cat "$SPLASH_PID" 2>/dev/null)" 2>/dev/null || break
		if command -v usleep >/dev/null 2>&1; then usleep 100000; else sleep 1; fi
		i=$((i + 1))
	done
}

splash_log() {
	[ -p "$SPLASH_FIFO" ] || return 0
	p=$(cat "$SPLASH_PID" 2>/dev/null)
	[ -n "$p" ] && kill -0 "$p" 2>/dev/null || return 0
	printf '%s\n' "$1" > "$SPLASH_FIFO" 2>/dev/null || true
}

splash_stop() {
	p=$(cat "$SPLASH_PID" 2>/dev/null)
	if [ -p "$SPLASH_FIFO" ] && [ -n "$p" ] && kill -0 "$p" 2>/dev/null; then
		printf 'QUIT\n' > "$SPLASH_FIFO" 2>/dev/null || true
		i=0
		while [ $i -lt 15 ] && kill -0 "$p" 2>/dev/null; do
			if command -v usleep >/dev/null 2>&1; then usleep 100000; else sleep 1; fi
			i=$((i + 1))
		done
	fi
	if [ -n "$p" ] && kill -0 "$p" 2>/dev/null; then
		kill "$p" 2>/dev/null || true
		sleep_half
		kill -0 "$p" 2>/dev/null && kill -9 "$p" 2>/dev/null || true
	fi
	rm -f "$SPLASH_PID" "$SPLASH_FIFO"
}

acquire_reclaim_lock() {
	if mkdir "$RECLAIM_LOCK" 2>/dev/null; then
		echo $$ > "$RECLAIM_LOCK/pid"
		return 0
	fi
	rp=$(cat "$RECLAIM_LOCK/pid" 2>/dev/null)
	if [ -n "$rp" ] && kill -0 "$rp" 2>/dev/null; then
		return 1
	fi
	rm -rf "$RECLAIM_LOCK"
	if mkdir "$RECLAIM_LOCK" 2>/dev/null; then
		echo $$ > "$RECLAIM_LOCK/pid"
		return 0
	fi
	return 1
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

use_pure_linux() {
	[ "${ROSSINI_OURSIDE_PHASE1:-0}" != 1 ] && [ -x "$DIR/bin/rossini-powerd" ]
}

use_pure_netd() {
	[ "${ROSSINI_OURSIDE_PHASE1:-0}" != 1 ] && [ "${ROSSINI_OURSIDE_NETD:-1}" != 0 ] &&
	[ ! -f "$HOME_DIR/config/netd-legacy" ] && [ -x "$DIR/bin/rossini-netd" ]
}

use_pure_btd() {
	[ "${ROSSINI_OURSIDE_PHASE1:-0}" != 1 ] && [ "${ROSSINI_OURSIDE_BTD:-1}" != 0 ] &&
	[ ! -f "$HOME_DIR/config/btd-legacy" ] && [ -x "$DIR/bin/rossini-btd" ]
}

# Pure Amazon telemetry, cloud sync, DRM/policy, push messaging, and idle store/media jobs.
# Never includes Bluetooth (btmanagerd/acsbtfd/audiomgrd/broadcastd/ipcservicemanager), USB MTP (volumd/mtp),
# MT6631 firmware (wmt), or core IPC/OS daemons (dbus/lipcd/session_keeper/tee-supplicant/mdpd/syslog/cron).
AMAZON_BLOAT_JOBS="minerva_service platformmetricsd minervaproxy minervad odot logmgr battstressd perfd acedropboxd rcm adm registrationd todo archive dpmd demd playermgr_limit playermgr appmgrd dynconfig ttsorchestrator integrity_listener ace_messaging_service ace_eventmgr fqc-log"
# Subset needed by stock Xorg/KPPMainApp if Settings > Kindle is opened (dynconfig must precede x_prelaunch).
STOCK_KINDLE_DEPS="dynconfig demd dpmd ace_eventmgr ace_messaging_service appmgrd playermgr playermgr_limit registrationd todo"

stop_amazon_bloat() {
	[ "${ROSSINI_OURSIDE_KEEP_BLOAT:-0}" = 1 ] && return 0
	n=0
	for j in $AMAZON_BLOAT_JOBS; do
		if initctl status "$j" 2>/dev/null | grep -q 'start/'; then
			initctl stop "$j" >>"$LOG" 2>&1 || true
			n=$((n + 1))
		fi
	done
	# demd runs under `su framework -c "exec demd"`, so stopping the job can leave the child running
	if command -v pidof >/dev/null 2>&1; then
		for p in $(pidof demd 2>/dev/null); do kill "$p" 2>/dev/null || true; done
	fi
	[ "$n" -gt 0 ] && note "bloat: stopped $n Amazon telemetry/cloud job(s)"
	return 0
}

start_stock_kindle_deps() {
	for j in $STOCK_KINDLE_DEPS; do
		if initctl status "$j" 2>/dev/null | grep -q 'stop/'; then
			initctl start "$j" >>"$LOG" 2>&1 || true
		fi
	done
}

netd_alive() {
	[ -S "$NETD_SOCK" ] || return 1
	if [ -f "$NETD_PID" ]; then
		p=$(cat "$NETD_PID" 2>/dev/null)
		[ -n "$p" ] && kill -0 "$p" 2>/dev/null && return 0
	fi
	command -v pidof >/dev/null 2>&1 && [ -n "$(pidof rossini-netd 2>/dev/null)" ]
}

stop_rossini_netd() {
	pids=""
	if [ -f "$NETD_PID" ]; then
		p=$(cat "$NETD_PID" 2>/dev/null)
		[ -n "$p" ] && pids="$p"
		rm -f "$NETD_PID"
	fi
	if command -v pidof >/dev/null 2>&1; then
		for p in $(pidof rossini-netd 2>/dev/null); do
			case " $pids " in *" $p "*) ;; *) pids="$pids $p" ;; esac
		done
	fi
	for p in $pids; do kill "$p" 2>/dev/null || true; done
	if [ -n "$pids" ]; then
		max=8
		command -v usleep >/dev/null 2>&1 || max=2
		i=0
		while [ $i -lt $max ]; do
			alive=0
			for p in $pids; do kill -0 "$p" 2>/dev/null && alive=1; done
			[ $alive = 0 ] && break
			sleep_half
			i=$((i + 1))
		done
		for p in $pids; do kill -9 "$p" 2>/dev/null || true; done
	fi
	rm -f "$NETD_SOCK"
}

start_rossini_netd() {
	netd_alive && return 0
	[ -x "$DIR/bin/rossini-netd" ] || { note "netd: $DIR/bin/rossini-netd missing"; return 1; }
	# Ensure MT6631 combo-chip firmware loader (wmt_service) is up before touching /dev/wmtWifi
	if [ -f /etc/upstart/wmt.conf ] && ! initctl status wmt 2>/dev/null | grep -q 'start/running'; then
		initctl start wmt >>"$LOG" 2>&1 || true
		i=0
		while [ ! -e /dev/wmtWifi ] && [ $i -lt 10 ]; do sleep_half; i=$((i + 1)); done
	fi
	mkdir -p "$(dirname "$NETD_LOG")" 2>/dev/null || true
	rm -f "$NETD_SOCK"
	if command -v setsid >/dev/null 2>&1; then
		ROSSINI_NETD_SOCK="$NETD_SOCK" setsid "$DIR/bin/rossini-netd" </dev/null >>"$NETD_LOG" 2>&1 &
	else
		ROSSINI_NETD_SOCK="$NETD_SOCK" "$DIR/bin/rossini-netd" </dev/null >>"$NETD_LOG" 2>&1 &
	fi
	echo $! > "$NETD_PID"
	i=0
	while [ ! -S "$NETD_SOCK" ] && [ $i -lt 30 ]; do
		if command -v usleep >/dev/null 2>&1; then usleep 100000; else sleep 1; fi
		i=$((i + 1))
	done
	if [ -S "$NETD_SOCK" ]; then
		note "netd: started rossini-netd (pid $(cat "$NETD_PID" 2>/dev/null), sock=$NETD_SOCK)"
		return 0
	fi
	note "netd: rossini-netd failed to create $NETD_SOCK"
	stop_rossini_netd
	return 1
}

stop_stock_net() {
	[ -x "$DIR/netd-migrate.sh" ] && /bin/sh "$DIR/netd-migrate.sh" >>"$LOG" 2>&1 || true
	initctl stop wifid >>"$LOG" 2>&1 || true
	initctl stop wifis >>"$LOG" 2>&1 || true
	initctl stop cmd >>"$LOG" 2>&1 || true
	initctl stop tzd >>"$LOG" 2>&1 || true
	i=0
	while [ $i -lt 10 ]; do
		if initctl status wifid 2>/dev/null | grep -q 'stop/waiting' &&
		   initctl status cmd 2>/dev/null | grep -q 'stop/waiting'; then
			break
		fi
		sleep_half
		i=$((i + 1))
	done
}

start_stock_net() {
	stop_rossini_netd
	for j in cmd wifid tzd; do
		if initctl status "$j" 2>/dev/null | grep -q 'stop/'; then
			initctl start "$j" >>"$LOG" 2>&1 || true
		fi
	done
	if [ -e /sys/class/net/wlan0 ] && initctl status wifis 2>/dev/null | grep -q 'stop/'; then
		initctl start wifis >>"$LOG" 2>&1 || true
	fi
}

btd_alive() {
	[ -S "$BTD_SOCK" ] || return 1
	if [ -f "$BTD_PID" ]; then
		p=$(cat "$BTD_PID" 2>/dev/null)
		[ -n "$p" ] && kill -0 "$p" 2>/dev/null && return 0
	fi
	command -v pidof >/dev/null 2>&1 && [ -n "$(pidof rossini-btd 2>/dev/null)" ]
}

stop_rossini_btd() {
	pids=""
	if [ -f "$BTD_PID" ]; then
		p=$(cat "$BTD_PID" 2>/dev/null)
		[ -n "$p" ] && pids="$p"
		rm -f "$BTD_PID"
	fi
	if command -v pidof >/dev/null 2>&1; then
		for p in $(pidof rossini-btd 2>/dev/null); do
			case " $pids " in *" $p "*) ;; *) pids="$pids $p" ;; esac
		done
	fi
	for p in $pids; do kill "$p" 2>/dev/null || true; done
	if [ -n "$pids" ]; then
		max=8
		command -v usleep >/dev/null 2>&1 || max=2
		i=0
		while [ $i -lt $max ]; do
			alive=0
			for p in $pids; do kill -0 "$p" 2>/dev/null && alive=1; done
			[ $alive = 0 ] && break
			sleep_half
			i=$((i + 1))
		done
		for p in $pids; do kill -9 "$p" 2>/dev/null || true; done
	fi
	rm -f "$BTD_SOCK" "$BTD_PCM"
}

start_rossini_btd() {
	btd_alive && return 0
	[ -x "$DIR/bin/rossini-btd" ] || { note "btd: $DIR/bin/rossini-btd missing"; return 1; }
	# Ensure MT6631 combo-chip firmware loader (wmt_service) is up before touching /dev/stpbt
	if [ -f /etc/upstart/wmt.conf ] && ! initctl status wmt 2>/dev/null | grep -q 'start/running'; then
		initctl start wmt >>"$LOG" 2>&1 || true
	fi
	i=0
	while [ ! -e "$BTD_DEV" ] && [ $i -lt 10 ]; do sleep_half; i=$((i + 1)); done
	# Load SCO kernel module so HFP wideband/narrowband headset mic works over /dev/rossini_sco
	if [ ! -e /dev/rossini_sco ] && [ -f "$DIR/bin/rossini_sco.ko" ]; then
		insmod "$DIR/bin/rossini_sco.ko" >>"$LOG" 2>&1 || true
	fi
	mkdir -p "$(dirname "$BTD_LOG")" 2>/dev/null || true
	rm -f "$BTD_SOCK" "$BTD_PCM"
	if command -v setsid >/dev/null 2>&1; then
		ROSSINI_BTD_SOCK="$BTD_SOCK" setsid "$DIR/bin/rossini-btd" --sock "$BTD_SOCK" --pcm "$BTD_PCM" --log "$BTD_LOG" </dev/null >>"$BTD_LOG" 2>&1 &
	else
		ROSSINI_BTD_SOCK="$BTD_SOCK" "$DIR/bin/rossini-btd" --sock "$BTD_SOCK" --pcm "$BTD_PCM" --log "$BTD_LOG" </dev/null >>"$BTD_LOG" 2>&1 &
	fi
	echo $! > "$BTD_PID"
	i=0
	while [ ! -S "$BTD_SOCK" ] && [ $i -lt 30 ]; do
		if command -v usleep >/dev/null 2>&1; then usleep 100000; else sleep 1; fi
		i=$((i + 1))
	done
	if [ -S "$BTD_SOCK" ]; then
		note "btd: started rossini-btd (pid $(cat "$BTD_PID" 2>/dev/null), sock=$BTD_SOCK)"
		return 0
	fi
	note "btd: rossini-btd failed to create $BTD_SOCK"
	stop_rossini_btd
	return 1
}

stop_stock_bt() {
	# Tear down any legacy rossini-hfp btmanagerd directly instead of calling `btstack.sh stop`
	# (which restarts Amazon's btmanagerd + acsbtfd and waits up to 23 s for BTstate).
	if [ -f "$HFP_PID" ]; then
		: > "$HFP_STOPPING"
		p=$(cat "$HFP_PID" 2>/dev/null)
		if [ -n "$p" ] && kill -0 "$p" 2>/dev/null; then
			kill "$p" 2>/dev/null || true
			i=0
			while [ $i -lt 4 ] && kill -0 "$p" 2>/dev/null; do sleep_half; i=$((i + 1)); done
			kill -0 "$p" 2>/dev/null && kill -9 "$p" 2>/dev/null || true
		fi
		rm -f "$HFP_PID"
	fi
	for j in acsbtfd btmanagerd audiomgrd broadcastd ipcservicemanager; do
		if initctl status "$j" 2>/dev/null | grep -q 'start/'; then
			initctl stop "$j" >>"$LOG" 2>&1 || true
		fi
	done
	# Ensure no stray btmanagerd holds /dev/stpbt open
	if command -v pidof >/dev/null 2>&1; then
		for p in $(pidof btmanagerd acsbtfd audiomgrd 2>/dev/null); do kill "$p" 2>/dev/null || true; done
	fi
	rm -f /var/tmp/rossini-hfp.cmd /var/tmp/rossini-hfp.wbs
	sleep_half
}

start_stock_bt() {
	stop_rossini_btd
	for j in ipcservicemanager broadcastd audiomgrd btmanagerd acsbtfd; do
		if initctl status "$j" 2>/dev/null | grep -q 'stop/'; then
			initctl start "$j" >>"$LOG" 2>&1 || true
		fi
	done
}

powerd_alive() {
	[ -S "$POWERD_SOCK" ] || return 1
	if [ -f "$POWERD_PID" ]; then
		p=$(cat "$POWERD_PID" 2>/dev/null)
		[ -n "$p" ] && kill -0 "$p" 2>/dev/null && return 0
	fi
	command -v pidof >/dev/null 2>&1 && [ -n "$(pidof rossini-powerd 2>/dev/null)" ]
}

stop_rossini_powerd() {
	pids=""
	if [ -f "$POWERD_PID" ]; then
		p=$(cat "$POWERD_PID" 2>/dev/null)
		[ -n "$p" ] && pids="$p"
		rm -f "$POWERD_PID"
	fi
	if command -v pidof >/dev/null 2>&1; then
		for p in $(pidof rossini-powerd 2>/dev/null); do
			case " $pids " in *" $p "*) ;; *) pids="$pids $p" ;; esac
		done
	fi
	for p in $pids; do kill "$p" 2>/dev/null || true; done
	if [ -n "$pids" ]; then
		max=8
		command -v usleep >/dev/null 2>&1 || max=2
		i=0
		while [ $i -lt $max ]; do
			alive=0
			for p in $pids; do kill -0 "$p" 2>/dev/null && alive=1; done
			[ $alive = 0 ] && break
			sleep_half
			i=$((i + 1))
		done
		for p in $pids; do kill -9 "$p" 2>/dev/null || true; done
	fi
	rm -f "$POWERD_SOCK"
}

start_rossini_powerd() {
	init_fl=$1
	powerd_alive && return 0
	[ -x "$DIR/bin/rossini-powerd" ] || { note "powerd: $DIR/bin/rossini-powerd missing"; return 1; }
	mkdir -p "$(dirname "$POWERD_LOG")" 2>/dev/null || true
	rm -f "$POWERD_SOCK"
	case "$init_fl" in ''|*[!0-9]*) init_fl="" ;; esac
	if command -v setsid >/dev/null 2>&1; then
		ROSSINI_POWERD_SOCK="$POWERD_SOCK" ROSSINI_POWERD_INIT_LIGHT="$init_fl" \
			setsid "$DIR/bin/rossini-powerd" </dev/null >>"$POWERD_LOG" 2>&1 &
	else
		ROSSINI_POWERD_SOCK="$POWERD_SOCK" ROSSINI_POWERD_INIT_LIGHT="$init_fl" \
			"$DIR/bin/rossini-powerd" </dev/null >>"$POWERD_LOG" 2>&1 &
	fi
	echo $! > "$POWERD_PID"
	i=0
	while [ ! -S "$POWERD_SOCK" ] && [ $i -lt 30 ]; do
		if command -v usleep >/dev/null 2>&1; then usleep 100000; else sleep 1; fi
		i=$((i + 1))
	done
	if [ -S "$POWERD_SOCK" ]; then
		note "powerd: started rossini-powerd (pid $(cat "$POWERD_PID" 2>/dev/null), sock=$POWERD_SOCK${init_fl:+, init_light=$init_fl})"
		return 0
	fi
	note "powerd: rossini-powerd failed to create $POWERD_SOCK"
	stop_rossini_powerd
	return 1
}

stop_stock_x_powerd() {
	initctl stop x >>"$LOG" 2>&1 || true
	initctl stop powerd >>"$LOG" 2>&1 || true
	i=0
	while [ $i -lt 12 ]; do
		if initctl status x 2>/dev/null | grep -q 'stop/waiting' &&
		   initctl status powerd 2>/dev/null | grep -q 'stop/waiting'; then
			break
		fi
		sleep_half
		i=$((i + 1))
	done
}

power_state_now() {
	if [ -S "$POWERD_SOCK" ] && [ -x "$DIR/bin/rossini-powerd" ]; then
		ROSSINI_POWERD_SOCK="$POWERD_SOCK" "$DIR/bin/rossini-powerd" --cmd state 2>/dev/null || true
	else
		lipc-get-prop -s com.lab126.powerd state 2>/dev/null || true
	fi
}

stop_app_now() {
	[ -f "$APP_PID" ] || return 0
	p=$(cat "$APP_PID" 2>/dev/null)
	[ -n "$p" ] && kill -0 "$p" 2>/dev/null || return 0
	kill "$p" 2>/dev/null || true
	i=0
	while [ $i -lt 8 ] && kill -0 "$p" 2>/dev/null; do
		sleep_half
		i=$((i + 1))
	done
	kill -0 "$p" 2>/dev/null && kill -9 "$p" 2>/dev/null || true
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

# A deploy's swap is under way: its stage changed in the last 10 minutes (swap.sh touches it as it closes the app, and
# every file moved out changes it). A stage left by a swap that failed, or one waiting for the audio to stop, is not a
# swap: the guard watches as usual.
deploy_swapping() {
	[ -d "$DEPLOY_DIR" ] && [ -n "$(find "$DEPLOY_DIR" -maxdepth 0 -mmin -10 2>/dev/null)" ]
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
	initctl stop systemui 2>/dev/null || true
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

restore_stock_stack() {
	: > "$CHOSEN"
	splash_log ".. Stopping CyberSlate daemons..."
	stop_guard
	stop_kaf
	stop_rossini_powerd
	splash_log "OK Stopped rossini-powerd & guard"
	splash_log ".. Starting stock network stack..."
	start_stock_net
	splash_log "OK Started stock network (wifid, cmd, tzd)"
	splash_log ".. Starting stock Bluetooth stack..."
	start_stock_bt
	splash_log "OK Started stock Bluetooth stack"
	splash_log ".. Starting stock system services..."
	start_stock_kindle_deps
	splash_log "OK Started stock system services"
	[ -f "$WATCH_JOB" ] && stop_detached_watch
	if initctl status powerd 2>/dev/null | grep -q 'stop/'; then
		splash_log ".. Starting stock power manager..."
		initctl start powerd >>"$LOG" 2>&1 || true
		i=0
		while [ $i -lt 8 ]; do
			initctl status powerd 2>/dev/null | grep -q 'start/running' && break
			sleep_half
			i=$((i + 1))
		done
		splash_log "OK Started stock power manager"
	fi
	splash_log "OK Handing off to display & stock reader..."
	command -v usleep >/dev/null 2>&1 && usleep 300000 || true
	splash_stop
	if initctl status x 2>/dev/null | grep -q 'stop/'; then
		initctl start x >>"$LOG" 2>&1 || true
		i=0
		while [ $i -lt 16 ]; do
			initctl status x 2>/dev/null | grep -q 'start/running' && break
			sleep_half
			i=$((i + 1))
		done
		sleep_half
		sleep_half
	fi
	initctl start lab126_gui >>"$LOG" 2>&1 || true
}

do_fallback() {
	why=${1:-requested}
	note "fallback: $why — restoring stock Kindle UI"
	restore_stock_stack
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
	if [ ! -x "$DIR/bin/rossini" ] || { [ ! -x "$DIR/bin/rossini-powerd" ] && [ ! -x "$DIR/bin/rossini-kaf" ]; }; then
		say "on: refused (missing $DIR/bin/rossini or $DIR/bin/rossini-powerd)"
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
	powerd_alive && echo "rossini-powerd: running" || echo "rossini-powerd: stopped"
	netd_alive && echo "rossini-netd: running" || echo "rossini-netd: stopped"
	btd_alive && echo "rossini-btd: running" || echo "rossini-btd: stopped"
	kaf_alive && echo "rossini-kaf: running" || echo "rossini-kaf: stopped"
	echo "powerd: $(initctl status powerd 2>/dev/null || echo unknown)"
	echo "x: $(initctl status x 2>/dev/null || echo unknown)"
	echo "wifid: $(initctl status wifid 2>/dev/null || echo unknown)"
	echo "cmd: $(initctl status cmd 2>/dev/null || echo unknown)"
	echo "tzd: $(initctl status tzd 2>/dev/null || echo unknown)"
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
	if [ ! -x "$DIR/bin/rossini" ] || { [ ! -x "$DIR/bin/rossini-powerd" ] && [ ! -x "$DIR/bin/rossini-kaf" ]; }; then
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
	splash_start "Loading CyberSlate OS…"
	splash_log "OK Held back stock UI (lab126_gui, framework)"
	# Stop stock BT before stock powerd: acsbtfd's post-stop calls lipc-set-prop on com.lab126.powerd and hangs if powerd is already down.
	if use_pure_btd; then
		splash_log ".. Stopping stock Bluetooth stack..."
		stop_stock_bt
		splash_log "OK Stopped stock Bluetooth stack"
	fi
	if use_pure_linux; then
		init_fl=$(lipc-get-prop com.lab126.powerd flIntensity 2>/dev/null || true)
		splash_log ".. Stopping Xorg & stock powerd..."
		stop_stock_x_powerd
		stop_kaf
		splash_log "OK Stopped Xorg & stock powerd"
		if ! start_rossini_powerd "$init_fl"; then
			splash_log "FAIL rossini-powerd failed; restoring stock UI"
			do_fallback "rossini-powerd failed to start"
			exit 1
		fi
		splash_log "OK Started rossini-powerd (light=${init_fl:-0})"
		note "launch: pure-Linux mode active (x + stock powerd stopped; rossini-powerd + evdev running)"
	else
		start_kaf
		splash_log "OK Started rossini-kaf"
	fi
	if use_pure_netd; then
		splash_log ".. Stopping stock network stack..."
		stop_stock_net
		if ! start_rossini_netd; then
			splash_log "WARN rossini-netd failed; using stock network"
			note "launch: rossini-netd failed — restoring stock cmd/wifid/tzd"
			start_stock_net
		else
			splash_log "OK Started rossini-netd (wlan0)"
		fi
	fi
	if use_pure_btd; then
		if ! start_rossini_btd; then
			splash_log "WARN rossini-btd failed; using stock Bluetooth"
			note "launch: rossini-btd failed — restoring stock btmanagerd/acsbtfd/audiomgrd"
			start_stock_bt
		else
			splash_log "OK Started rossini-btd (/dev/stpbt)"
		fi
	fi
	start_watch
	splash_log "OK Started input watcher (/dev/input/event1)"
	rm -f "$KINDLE_SIDE" "$CHOSEN"
	splash_log "OK Launching CyberSlate Apps..."
	command -v usleep >/dev/null 2>&1 && usleep 250000 || true
	splash_stop
	note "launch: opening CyberSlate Apps"
	/bin/sh "$DIR/launch.sh" apps checked >>"$LOG" 2>&1 || true
	use_pure_linux && stop_amazon_bloat
	set_ondemand
	[ -f "$CHOSEN" ] && exit 0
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
		if deploy_swapping; then
			sleep "$GUARD_POLL"
			continue
		fi
		st=$(power_state_now)
		if [ -n "$st" ] && [ "$st" != active ]; then
			stalled=0
			sleep "$GUARD_POLL"
			continue
		fi
		if amazon_down; then
			if use_pure_linux; then
				powerd_alive || start_rossini_powerd ""
			else
				kaf_alive || start_kaf
			fi
			if use_pure_netd; then
				netd_alive || start_rossini_netd
			fi
			if use_pure_btd; then
				btd_alive || start_rossini_btd
			fi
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
	note "kindle: starting stock reader UI on demand"
	splash_start "Starting stock reader…"
	restore_stock_stack
	;;

reclaim)
	if ! acquire_reclaim_lock; then
		note "reclaim: already in progress — ignoring duplicate trigger"
		exit 0
	fi
	trap 'splash_stop; rm -rf "$RECLAIM_LOCK"' EXIT
	note "reclaim: returning from stock reader — stopping stock UI cleanly"
	splash_start "Loading CyberSlate OS…"
	[ "$RECLAIM_DELAY" -gt 0 ] 2>/dev/null && sleep "$RECLAIM_DELAY"
	rm -f "$CHOSEN" "$KINDLE_SIDE" "$KPP_STARTED"
	had_kpp=0; had_java=0; had_pillow=0
	if command -v pidof >/dev/null 2>&1; then
		[ -n "$(pidof KPPMainApp 2>/dev/null)" ] && had_kpp=1
		[ -n "$(pidof java 2>/dev/null)" ] && had_java=1
		[ -n "$(pidof pillow 2>/dev/null)" ] && had_pillow=1
	fi
	splash_log ".. Stopping stock UI (lab126_gui)..."
	initctl stop lab126_gui >>"$LOG" 2>&1 &
	stop_pid=$!
	i=0
	while [ $i -lt 30 ]; do
		if [ "$had_kpp" = 1 ] && [ -z "$(pidof KPPMainApp 2>/dev/null)" ]; then
			had_kpp=0; splash_log "OK Stopped reader app (KPPMainApp)"
		fi
		if [ "$had_pillow" = 1 ] && [ -z "$(pidof pillow 2>/dev/null)" ]; then
			had_pillow=0; splash_log "OK Stopped UI chrome (pillow)"
		fi
		if [ "$had_java" = 1 ] && [ -z "$(pidof java 2>/dev/null)" ]; then
			had_java=0; splash_log "OK Stopped Java runtime"
		fi
		amazon_down && break
		sleep_half
		i=$((i + 1))
	done
	wait "$stop_pid" 2>/dev/null || true
	stop_early_amazon_ui
	splash_log "OK Stopped stock UI & framework"
	: > "$ARMED"
	if use_pure_linux; then
		init_fl=$(lipc-get-prop com.lab126.powerd flIntensity 2>/dev/null || true)
		stop_app_now
		stop_detached_watch
		# Stop stock BT before stock powerd so acsbtfd's post-stop lipc call succeeds without timing out.
		if use_pure_btd; then
			splash_log ".. Stopping stock Bluetooth stack..."
			stop_stock_bt
			splash_log "OK Stopped stock Bluetooth stack"
		fi
		splash_log ".. Stopping Xorg & stock powerd..."
		stop_stock_x_powerd
		stop_kaf
		splash_log "OK Stopped Xorg & stock powerd"
		if ! start_rossini_powerd "$init_fl"; then
			splash_log "FAIL rossini-powerd failed; restoring stock UI"
			do_fallback "rossini-powerd failed on reclaim"
			exit 1
		fi
		splash_log "OK Started rossini-powerd (light=${init_fl:-0})"
		if use_pure_netd; then
			splash_log ".. Stopping stock network stack..."
			stop_stock_net
			if start_rossini_netd; then
				splash_log "OK Started rossini-netd (wlan0)"
			else
				splash_log "WARN rossini-netd failed; using stock network"
				start_stock_net
			fi
		fi
		if use_pure_btd; then
			if start_rossini_btd; then
				splash_log "OK Started rossini-btd (/dev/stpbt)"
			else
				splash_log "WARN rossini-btd failed; using stock Bluetooth"
				start_stock_bt
			fi
		fi
		start_watch
		splash_log "OK Started input watcher (/dev/input/event1)"
		splash_log "OK Launching CyberSlate Apps..."
		command -v usleep >/dev/null 2>&1 && usleep 250000 || true
		splash_stop
		ROSSINI_FROM_RECLAIM=1 /bin/sh "$DIR/launch.sh" apps checked >>"$LOG" 2>&1 || true
		stop_amazon_bloat
		note "reclaim: Amazon UI + x + powerd + bloat stopped; pure-Linux daemons + evdev Apps + guard active"
	else
		start_kaf
		start_watch
		splash_stop
		note "reclaim: Amazon UI stopped; rossini-kaf + watch + guard active"
	fi
	rm -rf "$RECLAIM_LOCK"
	trap - EXIT
	detach /bin/sh "$DIR/ourside.sh" guard
	;;

watch-restart)
	stop_detached_watch
	sleep 1
	start_watch
	;;

powerd-restart)
	cur_fl=""
	if [ -S "$POWERD_SOCK" ] && [ -x "$DIR/bin/rossini-powerd" ]; then
		cur_fl=$(ROSSINI_POWERD_SOCK="$POWERD_SOCK" "$DIR/bin/rossini-powerd" --cmd "light get" 2>/dev/null | awk '{print $2}')
	fi
	stop_rossini_powerd
	start_rossini_powerd "$cur_fl"
	;;

netd-restart)
	stop_rossini_netd
	start_rossini_netd
	;;

btd-restart)
	stop_rossini_btd
	stop_stock_bt
	start_rossini_btd
	;;

prune)
	stop_amazon_bloat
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
