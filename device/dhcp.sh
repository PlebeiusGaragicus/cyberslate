#!/bin/sh
# dhcp.sh — BusyBox udhcpc callback + lightweight NTP/RTC clock sync for cyberslate-netd.
#
#   udhcpc invokes:  dhcp.sh deconfig|bound|renew|nak   (with interface, ip, subnet, broadcast, router, dns, domain)
#   direct clock:    dhcp.sh ntp                        (sync UTC via ntpdate/sntp and write bd70528-rtc via hwclock)
#
# Writes BOTH /var/run/resolv.conf (/etc/resolv.conf symlink target on Rossini) and /tmp/resolv.conf atomically,
# notifies cyberslate-netd (`bound IP` / `deconfig`), refreshes kmdns on IP change, and runs a rate-limited NTP sync.

PATH=/sbin:/usr/sbin:/bin:/usr/bin:$PATH
export PATH

DIR=${CYBERSLATE_DIR:-/opt/cyberslate}
HOME_DIR=${CYBERSLATE_HOME:-/mnt/onboard/cyberslate}
NETD_BIN=${CYBERSLATE_NETD_BIN:-$DIR/bin/cyberslate-netd}
NETD_SOCK=${CYBERSLATE_NETD_SOCK:-/var/run/cyberslate/netd.sock}
RESOLV_RUN=${CYBERSLATE_RESOLV_RUN:-/etc/resolv.conf}
RESOLV_TMP=${CYBERSLATE_RESOLV_TMP:-/tmp/resolv.conf}
IF_STATE_DIR=${CYBERSLATE_IF_STATE_DIR:-/tmp}
NTP_STAMP=${CYBERSLATE_NTP_STAMP:-/tmp/cyberslate/ntp-ok}
NTP_GAP=${CYBERSLATE_NTP_GAP:-21600}
LOG=${CYBERSLATE_DHCP_LOG:-$HOME_DIR/logs/netd.txt}
mkdir -p "$(dirname "$NTP_STAMP")" 2>/dev/null || true

note() {
	mkdir -p "$(dirname "$LOG")" 2>/dev/null
	echo "$(date '+%F %T') dhcp: $1" >> "$LOG" 2>/dev/null || true
}

netd_tell() {
	[ -S "$NETD_SOCK" ] && [ -x "$NETD_BIN" ] &&
		CYBERSLATE_NETD_SOCK="$NETD_SOCK" "$NETD_BIN" --cmd "$@" >/dev/null 2>&1 || true
}

sync_clock() {
	# Skip if synced within NTP_GAP seconds and system clock looks plausible (>= 2024-01-01)
	now=$(date +%s 2>/dev/null || echo 0)
	if [ "$1" != force ] && [ "$now" -ge 1704067200 ] 2>/dev/null && [ -f "$NTP_STAMP" ]; then
		last=$(cat "$NTP_STAMP" 2>/dev/null || echo 0)
		case "$last" in ''|*[!0-9]*) last=0 ;; esac
		if [ $((now - last)) -lt "$NTP_GAP" ] 2>/dev/null; then
			return 0
		fi
	fi
	ok=0
	if [ -n "${CYBERSLATE_NTP_CMD:-}" ]; then
		if sh -c "$CYBERSLATE_NTP_CMD" >/dev/null 2>&1; then ok=1; fi
	elif command -v ntpdate >/dev/null 2>&1; then
		if ntpdate -u -b -t 5 time.cloudflare.com pool.ntp.org time.google.com >/dev/null 2>&1; then ok=1; fi
	elif command -v sntp >/dev/null 2>&1; then
		if sntp -S -t 5 time.cloudflare.com pool.ntp.org >/dev/null 2>&1; then ok=1; fi
	elif command -v ntpd >/dev/null 2>&1; then
		if ntpd -n -q -p time.cloudflare.com -p pool.ntp.org >/dev/null 2>&1; then ok=1; fi
	fi
	if [ "$ok" = 1 ]; then
		date +%s > "$NTP_STAMP" 2>/dev/null || true
		if [ -n "${CYBERSLATE_HWCLOCK_CMD:-}" ]; then
			sh -c "$CYBERSLATE_HWCLOCK_CMD" >/dev/null 2>&1 || true
		else
			/bin/busybox hwclock -w -u >/dev/null 2>&1 || hwclock -w -u >/dev/null 2>&1 || true
		fi
		note "ntp: clock synced ($(date -u '+%F %T UTC')) and written to RTC"
	else
		note "ntp: sync failed (offline or servers unreachable)"
	fi
}

refresh_kmdns() {
	[ -f /var/run/kmdns.pid ] || return 0
	p=$(cat /var/run/kmdns.pid 2>/dev/null)
	[ -n "$p" ] && kill "$p" 2>/dev/null || return 0
	i=0
	while [ $i -lt 5 ] && kill -0 "$p" 2>/dev/null; do sleep 1; i=$((i + 1)); done
	[ -x "$DIR/bin/sshd/kmdns" ] || return 0
	nm=
	[ -s "$HOME_DIR/config/ssh-name" ] && nm=$(head -c 40 "$HOME_DIR/config/ssh-name" | tr -cd 'a-z0-9-')
	[ -z "$nm" ] && [ -s /etc/hostname ] && nm=$(head -c 40 /etc/hostname | tr -cd 'a-z0-9-')
	start-stop-daemon -S -b -m -p /var/run/kmdns.pid -x "$DIR/bin/sshd/kmdns" -- "${nm:-kobo}" "$HOME_DIR/logs/kmdns.txt" 2>/dev/null || true
}

case "$1" in
ntp)
	sync_clock "${2:-force}"
	exit 0
	;;

kmdns)
	refresh_kmdns
	exit 0
	;;

deconfig)
	[ -n "$interface" ] && { /sbin/ifconfig "$interface" 0.0.0.0 2>/dev/null || ip addr flush dev "$interface" 2>/dev/null || true; }
	netd_tell deconfig
	;;

bound|renew)
	[ -n "$interface" ] || interface=wlan0
	BROADCAST=""
	NETMASK=""
	[ -n "$broadcast" ] && BROADCAST="broadcast $broadcast"
	[ -n "$subnet" ] && NETMASK="netmask $subnet"
	if [ "${CYBERSLATE_DHCP_DRY:-0}" != 1 ]; then
		/sbin/ifconfig "$interface" "$ip" $BROADCAST $NETMASK 2>/dev/null || true
		if [ -n "$router" ]; then
			while /sbin/route del default gw 0.0.0.0 dev "$interface" 2>/dev/null; do :; done
			if [ "$subnet" = "255.255.255.255" ]; then
				for r in $router; do
					ip route add "$r/32" dev "$interface" 2>/dev/null || true
				done
			fi
			for r in $router; do
				/sbin/route add default gw "$r" dev "$interface" 2>/dev/null || true
			done
		fi
	fi

	# Atomic resolv.conf write to BOTH /var/run/resolv.conf (/etc/resolv.conf symlink) and /tmp/resolv.conf.
	# When Tailscale MagicDNS (100.100.100.100) is active, keep it first so *.ts.net keeps resolving across
	# Wi-Fi reconnects and wakes while still recording the router's DHCP resolvers after it.
	tmpf="${RESOLV_RUN}.tmp.$$"
	mkdir -p "$(dirname "$RESOLV_RUN")" "$(dirname "$RESOLV_TMP")" 2>/dev/null || true
	: > "$tmpf"
	ts_dns=0
	if [ -S /var/run/cyberslate/tailscaled.sock ] && pidof tailscaled >/dev/null 2>&1; then
		ts_search=$(awk '/^search[[:space:]].*\.ts\.net/{print; exit}' "$RESOLV_RUN" 2>/dev/null || true)
		echo "nameserver 100.100.100.100" >> "$tmpf"
		[ -n "$ts_search" ] && echo "$ts_search" >> "$tmpf"
		ts_dns=1
	fi
	[ "$ts_dns" = 0 ] && [ -n "$domain" ] && echo "domain $domain" >> "$tmpf"
	got_dns=0
	for d in $dns; do
		echo "nameserver $d" >> "$tmpf"
		got_dns=1
	done
	[ "$got_dns" = 0 ] && [ "$ts_dns" = 0 ] && echo "nameserver 1.1.1.1" >> "$tmpf"
	chmod 644 "$tmpf" 2>/dev/null || true
	cp "$tmpf" "$RESOLV_TMP.tmp.$$" 2>/dev/null && chmod 644 "$RESOLV_TMP.tmp.$$" 2>/dev/null && mv "$RESOLV_TMP.tmp.$$" "$RESOLV_TMP" 2>/dev/null || true
	mv "$tmpf" "$RESOLV_RUN" 2>/dev/null || rm -f "$tmpf"

	{
		echo "ip=$ip"
		echo "broadcast=$broadcast"
		echo "subnet=$subnet"
		echo "gw=$router"
	} > "$IF_STATE_DIR/$interface" 2>/dev/null || true

	note "$1 $interface ip=$ip gw=${router:-none} dns=${dns:-fallback}"
	netd_tell bound "$ip"
	[ "${CYBERSLATE_DHCP_DRY:-0}" != 1 ] && [ "$1" = bound ] && refresh_kmdns
	# Non-blocking clock sync in background so udhcpc returns immediately
	if [ "${CYBERSLATE_DHCP_NO_NTP:-0}" != 1 ]; then
		if command -v setsid >/dev/null 2>&1; then
			setsid /bin/sh "$0" ntp auto </dev/null >/dev/null 2>&1 &
		else
			/bin/sh "$0" ntp auto </dev/null >/dev/null 2>&1 &
		fi
	fi
	;;

nak)
	note "nak on ${interface:-wlan0}: ${message:-unknown}"
	;;
esac
exit 0
