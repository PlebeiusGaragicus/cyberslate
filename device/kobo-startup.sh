#!/bin/sh
# kobo-startup.sh — Boot straight into CyberSlate on the Kobo Libra Colour (Monza / N428 / N428B)
# with zero Kobo UI, zero Kobo telemetry, and zero OTA updates: leaves /usr/local/Kobo/hindenburg
# and /usr/local/Kobo/nickel untouched on disk and unstarted, running our own cyberslate-powerd,
# cyberslate-netd, cyberslate-btd, and direct /dev/fb0 + Elan evdev CyberSlate over mdpd + udevd.
#
#   kobo-startup.sh on              install reversible 2-line hook in /etc/init.d/rcS (backs up rcS.stock)
#   kobo-startup.sh off             remove hook / restore /etc/init.d/rcS.stock, clear arming flag
#   kobo-startup.sh status          print installed/active/arming/powerd/netd/btd/nickel/guard status
#   kobo-startup.sh boot            called by /etc/init.d/rcS before hindenburg & nickel (exit 0 = took over,
#                                   exit 1 = fall through to stock Kobo UI)
#   kobo-startup.sh launch          start WMT radio modules, powerd, netd, btd, CyberSlate Apps, and guard
#   kobo-startup.sh guard           heartbeat & crash watchdog; falls back to stock Kobo UI on crash loop/stall
#   kobo-startup.sh kobo            stop CyberSlate + daemons and start stock hindenburg & nickel on demand
#   kobo-startup.sh reclaim         stop stock Kobo UI + daemons and launch CyberSlate
#   kobo-startup.sh usb on|off      export/unexport /mnt/onboard FAT32 over USB-C via Kobo's configfs g1 script
#   kobo-startup.sh app [APP]       start/restart CyberSlate (default: apps), forwarding CYBERSLATE_RESUME*
#   kobo-startup.sh powerd-restart|netd-restart|btd-restart|guard-restart   restart individual daemons
#   kobo-startup.sh poweroff|reboot stop daemons cleanly, sync, and poweroff or reboot
#
# Safety contract (guaranteed way back to stock Kobo UI):
#   1. Boot-once failsafe: before returning 0 to rcS, `boot` writes persistent /opt/cyberslate/boot-arming
#      (+ sync) and RAM /tmp/cyberslate/startup-armed. `cyberslate` deletes boot-arming ONLY after drawing a
#      frame AND handling a real touch or key press. A reboot before that clears boot-arming and returns 1
#      so rcS boots stock Kobo UI untouched.
#   2. USB escape hatches checked before holding anything back: /mnt/onboard/KOBO, /mnt/onboard/cyberslate/KOBO,
#      /tmp/cyberslate/kobo-chosen, or missing /opt/cyberslate/bin/cyberslate.
#   3. Watchdog guard: >3 consecutive crashes or a 180 s heartbeat stall (seen at two looks in a row, since the
#      second after a wake from a sleep looks like one) falls back to stock Kobo UI.
#   4. Hardware recovery: untouched mmcblk0p11 recovery partition stays intact.

DIR=${CYBERSLATE_DIR:-/opt/cyberslate}
HOME_DIR=${CYBERSLATE_HOME:-/mnt/onboard/cyberslate}
RCS=${CYBERSLATE_KOBO_RCS:-/etc/init.d/rcS}
RCS_STOCK=${RCS}.stock
HOOK_MARK="# cyberslate-kobo-hook"

ARMING=${CYBERSLATE_BOOT_ARMING:-$DIR/boot-arming}
ARMED=${CYBERSLATE_STARTUP_ARMED:-/tmp/cyberslate/startup-armed}
FALLBACK=${CYBERSLATE_BOOT_FALLBACK:-/tmp/cyberslate/boot-fallback}
CHOSEN=${CYBERSLATE_KOBO_CHOSEN:-/tmp/cyberslate/kindle-chosen}
KOBO_FILE=${CYBERSLATE_KOBO_FILE:-/mnt/onboard/KOBO}
KOBO_FILE2=${CYBERSLATE_KOBO_FILE2:-/mnt/onboard/cyberslate/KOBO}

HEARTBEAT=${CYBERSLATE_HEARTBEAT:-/tmp/cyberslate/heartbeat}
GUARD_PID=${CYBERSLATE_GUARD_PID:-/tmp/cyberslate/guard.pid}
POWERD_PID=${CYBERSLATE_POWERD_PID:-/tmp/cyberslate/powerd.pid}
POWERD_SOCK=${CYBERSLATE_POWERD_SOCK:-/var/run/cyberslate/powerd.sock}
POWERD_LOG=${CYBERSLATE_POWERD_LOG:-$HOME_DIR/logs/powerd.txt}
NETD_PID=${CYBERSLATE_NETD_PID:-/tmp/cyberslate/netd.pid}
NETD_SOCK=${CYBERSLATE_NETD_SOCK:-/var/run/cyberslate/netd.sock}
NETD_LOG=${CYBERSLATE_NETD_LOG:-$HOME_DIR/logs/netd.txt}
WPA_CONF=${CYBERSLATE_NETD_WPA_CONF:-/var/local/cyberslate/wpa_supplicant.conf}
BTD_PID=${CYBERSLATE_BTD_PID:-/tmp/cyberslate/btd.pid}
BTD_SOCK=${CYBERSLATE_BTD_SOCK:-/var/run/cyberslate/btd.sock}
BTD_PCM=${CYBERSLATE_BTD_PCM:-/var/run/cyberslate/a2dp.pcm}
BTD_LOG=${CYBERSLATE_BTD_LOG:-$HOME_DIR/logs/btd.txt}
BTD_DEV=${CYBERSLATE_BTD_DEV:-/dev/stpbt}
TAILSCALED_PID=${CYBERSLATE_TAILSCALED_PID:-/tmp/cyberslate/tailscaled.pid}
TAILSCALED_SOCK=${CYBERSLATE_TAILSCALED_SOCK:-/var/run/cyberslate/tailscaled.sock}
TAILSCALED_STATE=${CYBERSLATE_TAILSCALED_STATE:-/var/local/cyberslate/tailscale/tailscaled.state}
TAILSCALED_LOG=${CYBERSLATE_TAILSCALED_LOG:-$HOME_DIR/logs/tailscaled.txt}
APP_PID=${CYBERSLATE_APP_PID:-/tmp/cyberslate/app.pid}
KMDNS_PID=${CYBERSLATE_KMDNS_PID:-/var/run/kmdns.pid}
KOBO_VERSION=${CYBERSLATE_KOBO_VERSION:-/mnt/onboard/.kobo/version}
DEPLOY_DIR=${CYBERSLATE_DEPLOY_DIR:-$DIR/.deploy}
NICKEL_FIFO=${CYBERSLATE_NICKEL_FIFO:-/tmp/nickel-hardware-status}
LOG=${CYBERSLATE_STARTUP_LOG:-$HOME_DIR/logs/startup.txt}

GUARD_POLL=${CYBERSLATE_GUARD_POLL:-15}
GUARD_STALL=${CYBERSLATE_GUARD_STALL:-180}
GUARD_MAX_CRASH=${CYBERSLATE_GUARD_MAX_CRASH:-3}

mkdir -p -m 1777 /tmp/cyberslate 2>/dev/null || true
mkdir -p /var/run/cyberslate /var/local/cyberslate "$HOME_DIR/logs" "$HOME_DIR/config" 2>/dev/null || true

note() {
	mkdir -p "$(dirname "$LOG")" 2>/dev/null || true
	echo "$(date '+%F %T') $1" >> "$LOG" 2>/dev/null || true
}
say() { echo "$1"; note "$1"; }

sleep_half() {
	if command -v usleep >/dev/null 2>&1; then usleep 500000; else sleep 1; fi
}

SETSID=""
command -v setsid >/dev/null 2>&1 && SETSID=setsid

detach() {
	$SETSID "$@" </dev/null >/dev/null 2>&1 &
}

pid_alive() {
	[ -f "$1" ] || return 1
	p=$(cat "$1" 2>/dev/null)
	[ -n "$p" ] && kill -0 "$p" 2>/dev/null
}

kill_pidfile() {
	pf=$1
	name=$2
	pids=""
	if [ -f "$pf" ]; then
		p=$(cat "$pf" 2>/dev/null)
		[ -n "$p" ] && [ "$p" != "$$" ] && pids="$p"
		rm -f "$pf"
	fi
	if [ -n "$name" ] && command -v pidof >/dev/null 2>&1; then
		for p in $(pidof "$name" 2>/dev/null); do
			[ "$p" = "$$" ] && continue
			case " $pids " in *" $p "*) ;; *) pids="$pids $p" ;; esac
		done
	fi
	for p in $pids; do kill "$p" 2>/dev/null || true; done
	if [ -n "$pids" ]; then
		i=0
		while [ $i -lt 6 ]; do
			alive=0
			for p in $pids; do kill -0 "$p" 2>/dev/null && alive=1; done
			[ $alive = 0 ] && break
			sleep_half
			i=$((i + 1))
		done
		for p in $pids; do kill -9 "$p" 2>/dev/null || true; done
	fi
}

# ---- MT6631 CONNSYS radio bring-up (without nickel) ------------------------------------------------------------------
ensure_wmt() {
	moddir=/drivers/mt8113t-ntx/mt66xx
	if ! lsmod 2>/dev/null | grep -q '^wmt_drv '; then
		[ -f "$moddir/wmt_drv.ko" ] && insmod "$moddir/wmt_drv.ko" >>"$LOG" 2>&1 || true
	fi
	if ! pidof wmt_launcher >/dev/null 2>&1; then
		[ -x /usr/bin/wmt_loader ] && /usr/bin/wmt_loader >>"$LOG" 2>&1 || true
		[ -x /usr/bin/wmt_launcher ] && detach /usr/bin/wmt_launcher -p /lib/firmware
		sleep 1
	fi
	for m in wmt_chrdev_wifi wmt_cdev_bt wlan_drv_gen4m; do
		if ! lsmod 2>/dev/null | grep -q "^${m} "; then
			[ -f "$moddir/${m}.ko" ] && insmod "$moddir/${m}.ko" >>"$LOG" 2>&1 || true
		fi
	done
	i=0
	while [ $i -lt 20 ]; do
		[ -e /dev/wmtWifi ] && [ -e "$BTD_DEV" ] && break
		sleep_half
		i=$((i + 1))
	done
	[ -e /dev/wmtWifi ] && note "wmt: /dev/wmtWifi and $BTD_DEV ready" || note "wmt: warning: /dev/wmtWifi not ready yet"
}

migrate_wpa_conf() {
	[ -s "$WPA_CONF" ] && return 0
	[ -s /etc/wpa_supplicant/wpa_supplicant.conf ] || return 0
	mkdir -p "$(dirname "$WPA_CONF")" 2>/dev/null || true
	(umask 077 && cp /etc/wpa_supplicant/wpa_supplicant.conf "$WPA_CONF" && chmod 600 "$WPA_CONF") 2>/dev/null || return 0
	note "netd: imported saved Wi-Fi networks into $WPA_CONF (0600)"
}

# ---- CyberSlate daemons ----------------------------------------------------------------------------------------------
mtime_of() {
	stat -c %Y "$1" 2>/dev/null || stat -f %m "$1" 2>/dev/null || echo 0
}
deploy_swapping() {
	[ -d "$DEPLOY_DIR" ] || return 1
	now=$(date +%s 2>/dev/null || echo 0)
	mt=$(mtime_of "$DEPLOY_DIR")
	[ "$now" -gt 0 ] && [ "$mt" -gt 0 ] && [ $((now - mt)) -lt 600 ]
}

start_powerd() {
	[ -S "$POWERD_SOCK" ] && pid_alive "$POWERD_PID" && return 0
	[ -x "$DIR/bin/cyberslate-powerd" ] || { note "powerd: binary missing"; return 1; }
	rm -f "$POWERD_SOCK"
	CYBERSLATE_POWERD_SOCK="$POWERD_SOCK" \
	CYBERSLATE_POWERD_COVER_CONF="$HOME_DIR/config/startup.conf" \
	CYBERSLATE_POWERD_LIGHT_CONF="$HOME_DIR/config/light.conf" \
	CYBERSLATE_POWERD_BATTLOG="$HOME_DIR/logs/battery.tsv" \
	CYBERSLATE_POWERD_INIT_LIGHT="10" \
	CYBERSLATE_POWERD_INIT_WARMTH="4" \
	CYBERSLATE_POWERD_POWEROFF_CMD="/sbin/poweroff" \
	$SETSID "$DIR/bin/cyberslate-powerd" </dev/null >>"$POWERD_LOG" 2>&1 &
	echo $! > "$POWERD_PID"
	i=0
	while [ ! -S "$POWERD_SOCK" ] && [ $i -lt 30 ]; do usleep 100000 2>/dev/null || sleep 1; i=$((i + 1)); done
	[ -S "$POWERD_SOCK" ] && note "powerd: started (pid $(cat "$POWERD_PID" 2>/dev/null))"
}

# The slate's name on the network, NAME.local: what the owner set (config/ssh-name), or cyberslate- and the last
# four of its serial number, written there so that the shell (Settings › SSH) and dhcp.sh say the same. bin/sshd/kmdns
# answers for it while SSH is on, so that nothing has to know the slate's address, which changes with the network.
slate_name() {
	nm=
	[ -s "$HOME_DIR/config/ssh-name" ] && nm=$(head -c 40 "$HOME_DIR/config/ssh-name" | tr -cd 'a-z0-9-')
	if [ -z "$nm" ]; then
		sn=$(cut -d, -f1 "$KOBO_VERSION" 2>/dev/null | tr 'A-Z' 'a-z' | tr -cd 'a-z0-9')
		[ -n "$sn" ] && nm=cyberslate-$(printf '%s' "$sn" | tail -c 4)
		[ -n "$nm" ] && printf '%s\n' "$nm" > "$HOME_DIR/config/ssh-name" 2>/dev/null
	fi
	echo "${nm:-kobo}"
}

# It stays up under the stock Kobo UI too (`kobo`, a fallback): SSH does, and the name is how it is reached to come back.
start_kmdns() {
	if pid_alive "$KMDNS_PID"; then
		kp=$(cat "$KMDNS_PID" 2>/dev/null)
		[ -r "/proc/$kp/cmdline" ] || return 0
		grep -q kmdns "/proc/$kp/cmdline" 2>/dev/null && return 0   # (else: the number is another process's now)
	fi
	[ -x "$DIR/bin/sshd/kmdns" ] || return 0
	[ -f /tmp/cyberslate/kmdns.failed ] && return 0   # (it would not stay up: not tried again until asked: ssh start, kmdns)
	pidof sshd >/dev/null 2>&1 || return 0   # (a name only while there is something to log in to)
	nm=$(slate_name)
	$SETSID "$DIR/bin/sshd/kmdns" "$nm" "$HOME_DIR/logs/kmdns.txt" </dev/null >/dev/null 2>&1 &
	echo $! > "$KMDNS_PID"
	sleep_half
	if pid_alive "$KMDNS_PID"; then note "kmdns: answering for $nm.local"
	else : > /tmp/cyberslate/kmdns.failed; note "kmdns: did not stay up ($HOME_DIR/logs/kmdns.txt)"; fi
}

start_netd() {
	[ -S "$NETD_SOCK" ] && pid_alive "$NETD_PID" && return 0
	[ -x "$DIR/bin/cyberslate-netd" ] || { note "netd: binary missing"; return 1; }
	ensure_wmt
	migrate_wpa_conf
	rm -f "$NETD_SOCK"
	CYBERSLATE_NETD_SOCK="$NETD_SOCK" \
	CYBERSLATE_POWERD_SOCK="$POWERD_SOCK" \
	CYBERSLATE_NETD_WPA_CONF="$WPA_CONF" \
	CYBERSLATE_NETD_WPA_BIN="/bin/wpa_supplicant" \
	CYBERSLATE_NETD_RADIO_CONF="$HOME_DIR/config/radio.conf" \
	CYBERSLATE_NETD_DHCP_CMD="/sbin/udhcpc -f -i wlan0 -s $DIR/dhcp.sh -t 8 -T 2 -A 10" \
	CYBERSLATE_DIR="$DIR" \
	CYBERSLATE_HOME="$HOME_DIR" \
	CYBERSLATE_RESOLV_RUN="/etc/resolv.conf" \
	$SETSID "$DIR/bin/cyberslate-netd" </dev/null >>"$NETD_LOG" 2>&1 &
	echo $! > "$NETD_PID"
	i=0
	while [ ! -S "$NETD_SOCK" ] && [ $i -lt 30 ]; do usleep 100000 2>/dev/null || sleep 1; i=$((i + 1)); done
	[ -S "$NETD_SOCK" ] && note "netd: started (pid $(cat "$NETD_PID" 2>/dev/null))"
}

start_tailscale() {
	[ -x "$DIR/bin/tailscaled" ] || return 0
	[ -f "$TAILSCALED_STATE" ] || return 0   # opt-in: starts only once the slate has joined a tailnet
	[ -S "$TAILSCALED_SOCK" ] && pid_alive "$TAILSCALED_PID" && return 0
	mkdir -p "$(dirname "$TAILSCALED_STATE")" "$(dirname "$TAILSCALED_SOCK")" 2>/dev/null || true
	rm -f "$TAILSCALED_SOCK"
	GOGC=30 GOMEMLIMIT=32MiB SSL_CERT_FILE="$DIR/ca-certificates.crt" \
	$SETSID "$DIR/bin/tailscaled" \
		--no-logs-no-support \
		--state="$TAILSCALED_STATE" \
		--statedir="$(dirname "$TAILSCALED_STATE")" \
		--socket="$TAILSCALED_SOCK" \
		--tun=tailscale0 \
		</dev/null >>"$TAILSCALED_LOG" 2>&1 &
	echo $! > "$TAILSCALED_PID"
	i=0
	while [ ! -S "$TAILSCALED_SOCK" ] && [ $i -lt 30 ]; do usleep 100000 2>/dev/null || sleep 1; i=$((i + 1)); done
	[ -S "$TAILSCALED_SOCK" ] && note "tailscaled: started (pid $(cat "$TAILSCALED_PID" 2>/dev/null))"
}

start_btd() {
	[ -S "$BTD_SOCK" ] && pid_alive "$BTD_PID" && return 0
	[ -x "$DIR/bin/cyberslate-btd" ] || { note "btd: binary missing"; return 1; }
	ensure_wmt
	if [ ! -e /dev/rossini_sco ] && [ -f "$DIR/bin/monza_sco.ko" ]; then
		insmod "$DIR/bin/monza_sco.ko" >>"$LOG" 2>&1 || true
	fi
	rm -f "$BTD_SOCK" "$BTD_PCM"
	CYBERSLATE_BTD_SOCK="$BTD_SOCK" \
	CYBERSLATE_POWERD_SOCK="$POWERD_SOCK" \
	CYBERSLATE_BTD_RADIO_CONF="$HOME_DIR/config/radio.conf" \
	CYBERSLATE_BTD_LOG="$BTD_LOG" \
	$SETSID "$DIR/bin/cyberslate-btd" \
		--sock "$BTD_SOCK" --pcm "$BTD_PCM" \
		--db /var/local/cyberslate/btstack.tlv \
		--state "$HOME_DIR/config/bt-devices.conf" \
		</dev/null >>"$BTD_LOG" 2>&1 &
	echo $! > "$BTD_PID"
	i=0
	while [ ! -S "$BTD_SOCK" ] && [ $i -lt 30 ]; do usleep 100000 2>/dev/null || sleep 1; i=$((i + 1)); done
	[ -S "$BTD_SOCK" ] && note "btd: started (pid $(cat "$BTD_PID" 2>/dev/null))"
}

start_app() {
	app=${1:-apps}
	kill_pidfile "$APP_PID" cyberslate
	killall on-animator.sh 2>/dev/null || true
	mkdir -p "$HOME_DIR/logs" "$HOME_DIR/config" /mnt/onboard/books /mnt/onboard/received /mnt/onboard/audiobooks /mnt/onboard/podcasts 2>/dev/null || true
	PATH="$DIR/bin:/sbin:/usr/sbin:/bin:/usr/bin" \
	LD_LIBRARY_PATH="$DIR/lib" \
	CYBERSLATE_DIR="$DIR" \
	CYBERSLATE_HOME="$HOME_DIR" \
	CYBERSLATE_BOOKS="/mnt/onboard/books" \
	CYBERSLATE_RECEIVED="/mnt/onboard/received" \
	AUDIOBOOKS_DIR="/mnt/onboard/audiobooks" \
	PODCASTS_DIR="/mnt/onboard/podcasts" \
	CYBERSLATE_PYTHON="/opt/python3/bin/python3.14" \
	CYBERSLATE_CA_FILE="$DIR/ca-certificates.crt" \
	CYBERSLATE_LOG="$HOME_DIR/logs/apps.txt" \
	CYBERSLATE_NOWINDOW=1 \
	CYBERSLATE_EVDEV=1 \
	CYBERSLATE_BOOT_ARMING="$ARMING" \
	CYBERSLATE_POWERD_SOCK="$POWERD_SOCK" \
	CYBERSLATE_NETD_SOCK="$NETD_SOCK" \
	CYBERSLATE_BTD_SOCK="$BTD_SOCK" \
	WNKIT_SH="$DIR/whitenoise/wnkit.sh" \
	WNKIT_RUN="/tmp/cyberslate/wnkit" \
	CYBERSLATE_RESUME="${CYBERSLATE_RESUME:-}" \
	CYBERSLATE_RESUME_PLAY="${CYBERSLATE_RESUME_PLAY:-}" \
	$SETSID "$DIR/bin/cyberslate" "$app" </dev/null >>"$HOME_DIR/logs/apps.txt" 2>&1 &
	echo $! > "$APP_PID"
	note "app: started cyberslate $app (pid $(cat "$APP_PID" 2>/dev/null))"
}

stop_all_cyberslate() {
	kill_pidfile "$GUARD_PID" ""
	kill_pidfile "$APP_PID" cyberslate
	kill_pidfile "$TAILSCALED_PID" tailscaled
	kill_pidfile "$BTD_PID" cyberslate-btd
	kill_pidfile "$NETD_PID" cyberslate-netd
	kill_pidfile "$POWERD_PID" cyberslate-powerd
	rm -f "$POWERD_SOCK" "$NETD_SOCK" "$BTD_SOCK" "$BTD_PCM" "$TAILSCALED_SOCK"
}

mute_nickel_fifo() {
	# When Nickel isn't running, Kobo's udev scripts (bat/ac/plug/input/sd) block forever writing to
	# the readerless /tmp/nickel-hardware-status FIFO. Point it at /dev/null while CyberSlate runs
	# and reap any already-blocked udev helper shells (start_stock_kobo restores the real FIFO).
	if [ -p "$NICKEL_FIFO" ]; then
		rm -f "$NICKEL_FIFO" && ln -s /dev/null "$NICKEL_FIFO" 2>/dev/null || true
	fi
	if [ -d /proc ]; then
		for p in /proc/[0-9]*; do
			pid=${p#/proc/}
			[ "$pid" = "$$" ] && continue
			cmd=$(tr '\0' ' ' < "$p/cmdline" 2>/dev/null || true)
			case "$cmd" in
			*"/usr/local/Kobo/udev/bat"*|*"/usr/local/Kobo/udev/ac"*|*"/usr/local/Kobo/udev/plug"*|*"/usr/local/Kobo/udev/input"*)
				kill "$pid" 2>/dev/null || true ;;
			esac
		done
	fi
}

restore_nickel_fifo() {
	if [ ! -p "$NICKEL_FIFO" ]; then
		rm -f "$NICKEL_FIFO"
		mkfifo "$NICKEL_FIFO" 2>/dev/null || true
	fi
}

stop_stock_kobo() {
	mute_nickel_fifo
	# Stop sickel watchdog FIRST so killing nickel never triggers a Kobo watchdog reboot
	for p in sickel nickel strickel fontickel hindenburg mtkbtd btservice dhcpcd dhcpcd-dbus wpa_supplicant; do
		killall "$p" 2>/dev/null || true
	done
	sleep 1
	for p in sickel nickel strickel fontickel hindenburg mtkbtd; do
		killall -9 "$p" 2>/dev/null || true
	done
	# Wait briefly for killed Kobo processes to release /mnt/onboard file descriptors
	i=0
	while [ $i -lt 10 ]; do
		if ! pidof nickel sickel hindenburg strickel fontickel >/dev/null 2>&1; then break; fi
		usleep 200000 2>/dev/null || sleep 1
		i=$((i + 1))
	done
}

start_stock_kobo() {
	note "kobo: starting stock hindenburg + nickel"
	if [ -n "${CYBERSLATE_MOCK_STOCK_KOBO:-}" ]; then
		restore_nickel_fifo
		sh -c "$CYBERSLATE_MOCK_STOCK_KOBO" >>"$LOG" 2>&1 || true
		return 0
	fi
	restore_nickel_fifo
	# If nickel was SIGSTOPped during a live test, wake it back up cleanly
	for p in hindenburg fontickel strickel nickel sickel; do
		killall -CONT "$p" 2>/dev/null || true
	done
	export PATH="/sbin:/bin:/usr/sbin:/usr/bin:/usr/local/Kobo"
	export HOME="/"
	export USER="root"
	export PLATFORM=mt8113t-ntx
	export PRODUCT=monza
	export INTERFACE=wlan0
	export WIFI_MODULE=wlan_drv_gen4m
	export NICKEL_HOME=/mnt/onboard/.kobo
	export LD_LIBRARY_PATH=/usr/local/Kobo
	export LANG=en_US.UTF-8
	export QT_GSTREAMER_PLAYBIN_AUDIOSINK=mtkbtmwrpcaudiosink
	rm -f /mnt/onboard/.kobo/sickel_frozen
	if ! pidof dbus-daemon >/dev/null 2>&1; then
		mkdir -p /var/run/dbus
		/bin/dbus-uuidgen > /var/lib/dbus/machine-id 2>/dev/null || true
		/bin/dbus-daemon --system &
		i=0
		while [ ! -S /var/run/dbus/system_bus_socket ] && [ $i -lt 30 ]; do usleep 100000 2>/dev/null || sleep 1; i=$((i + 1)); done
	fi
	if ! pidof hindenburg >/dev/null 2>&1; then
		$SETSID /usr/local/Kobo/hindenburg </dev/null >/dev/null 2>&1 &
		sleep_half
	fi
	if ! pidof nickel >/dev/null 2>&1; then
		LIBC_FATAL_STDERR_=1 $SETSID /usr/local/Kobo/nickel -platform kobo -skipFontLoad </dev/null >>/tmp/cyberslate/nickel.log 2>&1 &
	fi
}

# ---- Watchdog guard --------------------------------------------------------------------------------------------------
run_guard() {
	echo $$ > "$GUARD_PID"
	crashes=0
	stalled=0
	note "guard: watching (poll=${GUARD_POLL}s stall=${GUARD_STALL}s max_crash=${GUARD_MAX_CRASH})"
	while [ ! -f "$CHOSEN" ] && [ ! -f "$FALLBACK" ]; do
		sleep "$GUARD_POLL"
		[ -f "$CHOSEN" ] || [ -f "$FALLBACK" ] && break
		# Skip checks while a deploy swap is in flight
		if deploy_swapping; then continue; fi
		# Skip checks while sleeping/suspended
		if [ -S "$POWERD_SOCK" ]; then
			st=$(CYBERSLATE_POWERD_SOCK="$POWERD_SOCK" "$DIR/bin/cyberslate-powerd" --cmd state 2>/dev/null | head -n 1)
			case "$st" in screenSaver*|readyToSuspend*|suspended*) continue ;; esac
		fi
		[ -S "$POWERD_SOCK" ] || start_powerd
		[ -S "$NETD_SOCK" ]   || start_netd
		[ -S "$BTD_SOCK" ]    || start_btd
		start_kmdns
		if ! pid_alive "$APP_PID"; then
			crashes=$((crashes + 1))
			note "guard: cyberslate exited (crash #$crashes/$GUARD_MAX_CRASH)"
			if [ "$crashes" -gt "$GUARD_MAX_CRASH" ]; then
				note "guard: too many crashes -> falling back to stock Kobo UI"
				do_fallback "crash-loop"
				exit 0
			fi
			start_app
			continue
		fi
		# A heartbeat as old as a sleep is not a stall: the shell does not beat asleep, and a look in the second after
		# the wake finds the file as the sleep left it. So a stall is one seen at two looks in a row, a poll apart,
		# which a frozen shell still is and a shell just woken is not (it beats within a second of the wake).
		if [ -f "$HEARTBEAT" ]; then
			now=$(date +%s 2>/dev/null || echo 0)
			hb=$(mtime_of "$HEARTBEAT")
			if [ "$now" -gt 0 ] && [ $((now - hb)) -gt "$GUARD_STALL" ]; then
				if [ "$stalled" = 1 ]; then
					note "guard: heartbeat stalled $((now - hb))s, at two looks -> falling back to stock Kobo UI"
					do_fallback "heartbeat-stall"
					exit 0
				fi
				stalled=1
				note "guard: no heartbeat for $((now - hb))s: looking once more in ${GUARD_POLL}s (a wake from a sleep looks so)"
				continue
			fi
		fi
		stalled=0
		crashes=0
	done
}

do_fallback() {
	why=${1:-manual}
	note "fallback: $why"
	: > "$FALLBACK"
	rm -f "$ARMING"
	stop_all_cyberslate
	start_stock_kobo
}

# ---- Boot hook (called from /etc/init.d/rcS) -------------------------------------------------------------------------
do_boot() {
	# Escape hatches: any of these returns 1 immediately so rcS boots stock Kobo UI untouched
	if [ -f "$CHOSEN" ] || [ -f "$KOBO_FILE" ] || [ -f "$KOBO_FILE2" ]; then
		note "boot: escape hatch present -> stock Kobo UI"
		return 1
	fi
	if [ ! -x "$DIR/bin/cyberslate" ]; then
		note "boot: $DIR/bin/cyberslate missing -> stock Kobo UI"
		return 1
	fi
	# Boot-once failsafe: persistent arming file survived a reboot without RAM armed marker
	if [ -f "$ARMING" ] && [ ! -f "$ARMED" ]; then
		rm -f "$ARMING"
		sync
		: > "$FALLBACK"
		note "boot: previous boot never cleared boot-arming -> standing aside for stock Kobo UI"
		return 1
	fi
	# Remount /mnt/onboard world-writable (fmask=0000,dmask=0000) BEFORE any daemon or app holds files open on it
	ensure_onboard_rw
	# Arm failsafe before taking over the screen
	date '+%F %T' > "$ARMING"
	sync
	: > "$ARMED"
	note "boot: armed failsafe, launching CyberSlate only (holding back hindenburg + nickel)"
	detach /bin/sh "$0" launch
	return 0
}

sync_kssh_pid() {
	# Mirror Kobo's OpenSSH daemon PID into /var/run/kssh.pid so Control Center & Settings > SSH reflect it
	sp=$(cat /var/run/sshd.pid 2>/dev/null || pidof sshd 2>/dev/null | awk '{print $NF}')
	if [ -n "$sp" ] && kill -0 "$sp" 2>/dev/null; then
		echo "$sp" > /var/run/kssh.pid
		[ -f /var/run/kssh.started ] || date +%s > /var/run/kssh.started
	else
		rm -f /var/run/kssh.pid /var/run/kssh.started
	fi
}

do_ssh() {
	case "$1" in
	start)
		mkdir -p /var/empty /dev/pts
		chmod 755 /var/empty
		grep -q ' /dev/pts ' /proc/mounts 2>/dev/null || mount -t devpts none /dev/pts -o mode=0622 2>/dev/null || true
		if ! pidof sshd >/dev/null 2>&1; then
			/usr/sbin/sshd
		fi
		sleep_half
		sync_kssh_pid
		date +%s > /var/run/kssh.started
		rm -f /tmp/cyberslate/kmdns.failed
		start_kmdns
		;;
	stop)
		kill_pidfile "$KMDNS_PID" kmdns
		sp=$(cat /var/run/kssh.pid 2>/dev/null || cat /var/run/sshd.pid 2>/dev/null)
		[ -n "$sp" ] && kill "$sp" 2>/dev/null || true
		rm -f /var/run/kssh.pid /var/run/kssh.started /var/run/sshd.pid
		;;
	status)
		sync_kssh_pid
		[ -f /var/run/kssh.pid ]
		;;
	*)
		echo "usage: $0 ssh start|stop|status" >&2; exit 2 ;;
	esac
}

ensure_onboard_rw() {
	# Stock rcS mounts /mnt/onboard with fmask=0022,dmask=0022; remount world-writable (0000) so sandboxed
	# jail_uid Python apps can write to CYBERSLATE_HOME=/mnt/onboard/cyberslate.
	if grep -q ' /mnt/onboard vfat ' /proc/mounts 2>/dev/null && ! grep -q ' /mnt/onboard vfat [^ ]*fmask=0000' /proc/mounts 2>/dev/null; then
		dev=$(awk '$2=="/mnt/onboard"{print $1; exit}' /proc/mounts)
		if [ -n "$dev" ]; then
			i=0
			unmounted=0
			while [ $i -lt 10 ]; do
				if umount /mnt/onboard 2>/dev/null; then unmounted=1; break; fi
				usleep 200000 2>/dev/null || sleep 1
				i=$((i + 1))
			done
			if [ $unmounted = 1 ]; then
				mount -t vfat -o noatime,nodiratime,shortname=mixed,utf8,fmask=0000,dmask=0000 "$dev" /mnt/onboard 2>/dev/null || \
					mount -t vfat -o noatime,nodiratime,shortname=mixed,utf8 "$dev" /mnt/onboard 2>/dev/null || true
			fi
		fi
	fi
	mkdir -p "$HOME_DIR/logs" "$HOME_DIR/config" /mnt/onboard/books /mnt/onboard/received /mnt/onboard/audiobooks /mnt/onboard/podcasts 2>/dev/null || true
	[ -f "$HOME_DIR/config/startup.conf" ] || printf 'start=only\n' > "$HOME_DIR/config/startup.conf" 2>/dev/null || true
	if grep -q ' /mnt/onboard vfat ' /proc/mounts 2>/dev/null && ! grep -q ' /mnt/onboard vfat [^ ]*fmask=0000' /proc/mounts 2>/dev/null; then
		note "onboard: warning: /mnt/onboard still not fmask=0000 (busy during remount)"
	fi
}

do_launch() {
	rm -f "$CHOSEN" "$FALLBACK"
	chmod 755 "$DIR" 2>/dev/null || true
	killall on-animator.sh 2>/dev/null || true
	mute_nickel_fifo
	ensure_onboard_rw
	ifconfig lo 127.0.0.1 up 2>/dev/null || true
	rm -rf /dev/mmcblk1* 2>/dev/null || true
	udevadm trigger 2>/dev/null &
	[ -e /drivers/mt8113t-ntx/misc/lowmem.ko ] && insmod /drivers/mt8113t-ntx/misc/lowmem.ko 2>/dev/null || true
	sync_kssh_pid
	slate_name >/dev/null   # (before the shell: it reads the name this writes)
	start_kmdns
	start_powerd
	start_netd
	start_tailscale
	start_btd
	start_app
	kill_pidfile "$GUARD_PID" ""
	detach /bin/sh "$0" guard
}

# ---- Install / remove reversible rcS hook ----------------------------------------------------------------------------
do_on() {
	[ -f "$RCS" ] || { say "error: $RCS not found"; exit 1; }
	if grep -q "$HOOK_MARK" "$RCS"; then
		say "already enabled in $RCS"
		return 0
	fi
	[ -f "$RCS_STOCK" ] || cp -p "$RCS" "$RCS_STOCK"
	tmp="${RCS}.new.$$"
	awk -v mark="$HOOK_MARK" -v self="$DIR/kobo-startup.sh" '
		!done && /\/usr\/local\/Kobo\/hindenburg/ {
			print mark
			print "[ -x " self " ] && " self " boot && exit 0"
			done = 1
		}
		{ print }
	' "$RCS" > "$tmp"
	if ! grep -q "$HOOK_MARK" "$tmp"; then
		rm -f "$tmp"
		say "error: could not find hindenburg line in $RCS"
		exit 1
	fi
	if ! sh -n "$tmp"; then
		rm -f "$tmp"
		say "error: generated $RCS failed sh -n; aborted"
		exit 1
	fi
	chmod 755 "$tmp"
	mv "$tmp" "$RCS"
	sync
	say "enabled CyberSlate-only boot hook in $RCS (stock backup: $RCS_STOCK)"
}

do_off() {
	rm -f "$ARMING" "$ARMED" "$FALLBACK"
	kill_pidfile "$GUARD_PID" ""
	if [ -f "$RCS_STOCK" ]; then
		cp -p "$RCS_STOCK" "${RCS}.restore.$$"
		mv "${RCS}.restore.$$" "$RCS"
		sync
		say "restored $RCS from $RCS_STOCK"
	elif [ -f "$RCS" ] && grep -q "$HOOK_MARK" "$RCS"; then
		tmp="${RCS}.strip.$$"
		grep -v -e "$HOOK_MARK" -e 'kobo-startup\.sh boot' "$RCS" > "$tmp"
		sh -n "$tmp" && chmod 755 "$tmp" && mv "$tmp" "$RCS"
		sync
		say "removed hook from $RCS"
	else
		say "hook not installed in $RCS"
	fi
}

do_status() {
	hook=off
	[ -f "$RCS" ] && grep -q "$HOOK_MARK" "$RCS" && hook=on
	echo "hook=$hook"
	echo "arming=$([ -f "$ARMING" ] && echo yes || echo no)"
	echo "powerd=$([ -S "$POWERD_SOCK" ] && echo up || echo down)"
	echo "netd=$([ -S "$NETD_SOCK" ] && echo up || echo down)"
	echo "tailscale=$([ -S "$TAILSCALED_SOCK" ] && echo up || echo down)"
	echo "btd=$([ -S "$BTD_SOCK" ] && echo up || echo down)"
	echo "cyberslate=$(pidof cyberslate 2>/dev/null || echo down)"
	echo "nickel=$(pidof nickel 2>/dev/null || echo down)"
	echo "guard=$(pid_alive "$GUARD_PID" && cat "$GUARD_PID" || echo down)"
	[ "$hook" = on ]
}

do_usb() {
	[ -x /usr/local/Kobo/udev/usb ] || { say "usb: /usr/local/Kobo/udev/usb not found"; exit 1; }
	case "$1" in
	on|add)
		ACTION=add PLATFORM=mt8113t-ntx PRODUCT_ID=0x4237 VERSION=cyberslate SN=CYBERSLATE /usr/local/Kobo/udev/usb
		;;
	off|remove)
		ACTION=remove PLATFORM=mt8113t-ntx PRODUCT_ID=0x4237 VERSION=cyberslate SN=CYBERSLATE /usr/local/Kobo/udev/usb
		;;
	*)
		echo "usage: $0 usb on|off" >&2; exit 2 ;;
	esac
}

case "$1" in
on)       do_on ;;
off)      do_off ;;
status)   do_status ;;
boot)     do_boot ;;
launch)   do_launch ;;
guard)    run_guard ;;
kobo)
	: > "$CHOSEN"
	stop_all_cyberslate
	start_stock_kobo
	;;
reclaim)
	rm -f "$CHOSEN" "$FALLBACK"
	stop_all_cyberslate
	stop_stock_kobo
	do_launch
	;;
fallback) do_fallback "${2:-manual}" ;;
usb)      do_usb "$2" ;;
ssh)      do_ssh "$2" ;;
name)     echo "$(slate_name).local" ;;
kmdns)    rm -f /tmp/cyberslate/kmdns.failed; start_kmdns ;;
app)      start_app "${2:-apps}" ;;
powerd-restart)
	kill_pidfile "$POWERD_PID" cyberslate-powerd
	rm -f "$POWERD_SOCK"
	start_powerd
	;;
netd-restart)
	kill_pidfile "$NETD_PID" cyberslate-netd
	rm -f "$NETD_SOCK"
	start_netd
	;;
btd-restart)
	kill_pidfile "$BTD_PID" cyberslate-btd
	rm -f "$BTD_SOCK" "$BTD_PCM"
	start_btd
	;;
tailscale-restart)
	kill_pidfile "$TAILSCALED_PID" tailscaled
	rm -f "$TAILSCALED_SOCK"
	start_tailscale
	;;
guard-restart)
	kill_pidfile "$GUARD_PID" ""
	detach /bin/sh "$0" guard
	;;
poweroff)
	note "poweroff requested"
	stop_all_cyberslate
	sync
	${CYBERSLATE_POWEROFF_CMD:-/sbin/poweroff}
	;;
reboot)
	note "reboot requested"
	stop_all_cyberslate
	sync
	${CYBERSLATE_REBOOT_CMD:-/sbin/reboot}
	;;
*)
	echo "usage: $0 on|off|status|boot|launch|guard|guard-restart|app|powerd-restart|netd-restart|btd-restart|kobo|reclaim|fallback|usb|ssh|name|kmdns|poweroff|reboot" >&2
	exit 2 ;;
esac
