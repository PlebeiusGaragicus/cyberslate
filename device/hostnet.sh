#!/bin/sh
# hostnet.sh — runs CyberSlate's own Wi-Fi access point so a phone can connect directly without a shared network.
# Deployed as /opt/cyberslate/hostnet.sh.
#
#   hostnet.sh start [OWNER_PID] [local]  → "on SSID PSK IP", or "fail WHY"
#   hostnet.sh stop                       → restores normal Wi-Fi via cyberslate-netd
#   hostnet.sh status                     → "on SSID PSK IP STATIONS" or "off"
#   hostnet.sh wifi-apply                 → applies queued Wi-Fi networks in cyberslate-netd
#
# The radio is cyberslate-netd's (docs/own-stack.md, "Wi-Fi"): the station side is paused and resumed by it, and the
# radio's mode, an access point and a station again, is asked of it (radio_mode). This script's own part is what runs
# on ap0: hostapd, the addresses, DHCP and DNS, the firewall's three ports, and the guard that ends it.
#
# BusyBox ash. Log: $CYBERSLATE_HOME/logs/hostnet.txt.
# Tests (tests/hostnet-test.py): HOSTNET_RUN (its folder), CYBERSLATE_NETD_SOCK and CYBERSLATE_NETD_WMT_DEV (the
# daemon's own two: its socket, the radio's node).
D=${CYBERSLATE_DIR:-/opt/cyberslate}
H=${CYBERSLATE_HOME:-/mnt/onboard/cyberslate}
R=${HOSTNET_RUN:-/var/run/hostnet}
HOSTAPD=$D/bin/hostapd
NETD=$D/bin/cyberslate-netd
NETD_SOCK=${CYBERSLATE_NETD_SOCK:-/var/run/cyberslate/netd.sock}
WMT=${CYBERSLATE_NETD_WMT_DEV:-/dev/wmtWifi}
POWERD=$D/bin/cyberslate-powerd
IP=10.42.0.1
NET=10.42.0
MAX_SECS=1800
LOG=$H/logs/hostnet.txt
mkdir -p $R "$H/logs"
log() { echo "$(date '+%F %T') $*" >> "$LOG"; }
alive() { [ -f "$1" ] && kill -0 "$(cat "$1")" 2>/dev/null; }
netd_up() { [ -S "$NETD_SOCK" ] && [ -x "$NETD" ]; }

# radio_mode ap-start A | ap-stop S: the radio an access point (the driver makes ap0), or a station again. It is
# asked of cyberslate-netd, whose answer stands: its refusal is one. With no netd answering (none runs, or one that
# does not know the command), the letter is written to the radio's node from here, so that the slate's own network
# still comes up and, whatever became of the daemon, still comes down.
radio_mode() {
	if netd_up; then
		a=$("$NETD" --cmd "$1" 2>&1)
		case "$a" in
		ok*) return 0 ;;
		""|"err unknown command") ;;
		*) log "$1: cyberslate-netd: $a"; return 1 ;;
		esac
	fi
	log "$1: no cyberslate-netd answers: $2 to $WMT from here"
	echo "$2" > "$WMT"
}

stop_net() {
	exec 8> $R/stoplock
	flock 8
	# (wireless: a start that failed after it paused the station has Wi-Fi put back as it was)
	[ -f $R/state ] || [ -f $R/hostapd.pid ] || [ -f $R/wireless ] || { exec 8>&-; echo "off"; return 0; }
	log "stop: $1"
	rm -f $R/state
	for p in hostapd udhcpd dnsd; do
		[ -f $R/$p.pid ] && kill "$(cat $R/$p.pid)" 2>/dev/null
		rm -f $R/$p.pid
	done
	strays
	for r in "udp --dport 67" "udp --dport 53" "tcp --dport 80"; do
		iptables -D INPUT -i ap0 -p $r -j ACCEPT 2>/dev/null
	done
	sleep 1
	ip addr flush dev ap0 2>/dev/null
	ip link show ap0 > /dev/null 2>&1 && radio_mode ap-stop S && sleep 3
	ip link set wlan0 down
	iw dev wlan0 set type managed 2>/dev/null
	ip link set wlan0 up
	if netd_up; then
		want=$(cat $R/wireless 2>/dev/null)
		if [ "$want" = 0 ]; then
			"$NETD" --cmd ap-resume 0 > /dev/null 2>&1
			log "back: Wi-Fi off, as it was (cyberslate-netd)"
		else
			"$NETD" --cmd ap-resume 1 > /dev/null 2>&1
			i=0; s=
			while [ $i -lt 30 ]; do
				s=$("$NETD" --cmd state 2>/dev/null)
				[ "$s" = CONNECTED ] && break
				sleep 2; i=$((i + 2))
			done
			log "back: Wi-Fi $s after ${i} s (cyberslate-netd)"
		fi
	fi
	if [ -f /var/run/kmdns.pid ] && [ -x "$D/dhcp.sh" ]; then
		sh "$D/dhcp.sh" kmdns 2>/dev/null || true
	fi
	rm -f $R/wireless
	wifi_apply
	if [ "$1" != guard ] && alive $R/guard.pid; then kill "$(cat $R/guard.pid)" 2>/dev/null; fi
	rm -f $R/guard.pid
	exec 8>&-
	echo "off"
}

wifi_apply() {
	P=${CYBERSLATE_SECRETS:-/var/local/cyberslate}/wifi-pending
	[ -f "$P" ] || return 0
	while IFS="	" read -r e m k; do
		[ -n "$e" ] || continue
		if netd_up; then
			tf="${CYBERSLATE_SECRETS:-/var/local/cyberslate}/.wifi-add.$$"
			(umask 077; printf '%s\n%s\n%s\n' "$e" "$([ "$m" = none ] && echo 0 || echo 1)" "$k" > "$tf")
			if "$NETD" --cmd add-file "$tf" > /dev/null 2>&1; then log "wifi: \"$e\" saved (cyberslate-netd)"
			else rm -f "$tf"; log "wifi: \"$e\" NOT saved (cyberslate-netd)"; fi
		fi
	done < "$P"
	rm -f "$P"
}

strays() {
	for p in $(pidof hostapd udhcpd dnsd); do
		if tr '\0' ' ' 2>/dev/null < /proc/$p/cmdline | grep -qE "$R|/tmp/ap/"; then
			kill "$p" 2>/dev/null && log "stray $(tr '\0' ' ' < /proc/$p/cmdline 2>/dev/null) ($p) stopped"
		fi
	done
}

fail() {
	log "start failed: $1"
	stop_net "a failed start" > /dev/null
	echo "fail $1"
	exit 1
}

case "$1" in
start)
	m=$(sed -n 's/^mode=//p' "${RADIO_CONF:-$H/config/radio.conf}" 2>/dev/null)
	if [ -n "$m" ]; then log "start refused: $m holds Wi-Fi off"; echo "fail $m holds Wi-Fi off"; exit 1; fi
	if alive $R/hostapd.pid && [ -f $R/state ]; then echo "on $(cat $R/state)"; exit 0; fi
	[ -x "$HOSTAPD" ] || { echo "fail no hostapd"; exit 1; }
	exec 8> $R/stoplock
	flock 8
	exec 8>&-
	strays
	exec 9> $R/lock
	flock -n 9 || { echo "fail busy"; exit 1; }
	if netd_up; then
		w=$("$NETD" --cmd radio 2>/dev/null)
		echo "${w:-1}" > $R/wireless
		if [ "$w" = 0 ]; then
			"$NETD" --cmd on > /dev/null 2>&1
			i=0
			while [ $i -lt 20 ] && ! ip link show wlan0 > /dev/null 2>&1; do sleep 1; i=$((i + 1)); done
		fi
		mac=$(tr -d ':' < /sys/class/net/wlan0/address 2>/dev/null | tr 'a-f' 'A-F')
		ssid="CyberSlate-$(echo "$mac" | tail -c 5)"
		psk=$(tr -dc 'abcdefghjkmnpqrstuvwxyz23456789' < /dev/urandom 2>/dev/null | head -c 10)
		[ -n "$HOSTNET_PSK" ] && psk=$HOSTNET_PSK
		[ ${#psk} -ge 8 ] || fail "no random password"
		log "start: $ssid for ${2:-no owner} (cyberslate-netd)"
		"$NETD" --cmd ap-pause > /dev/null 2>&1
		sleep 1
	else
		fail "cyberslate-netd not running"
	fi
	radio_mode ap-start A || fail "AP mode refused"
	i=0
	while [ $i -lt 10 ] && ! ip link show ap0 > /dev/null 2>&1; do sleep 1; i=$((i + 1)); done
	ip link show ap0 > /dev/null 2>&1 || fail "no ap0"
	umask 077
	cat > $R/hostapd.conf <<EOF
interface=ap0
driver=nl80211
ctrl_interface=$R/ctrl
ssid=$ssid
country_code=US
hw_mode=g
channel=6
ieee80211n=1
wmm_enabled=1
auth_algs=1
wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_passphrase=$psk
EOF
	"$HOSTAPD" -B -P $R/hostapd.pid $R/hostapd.conf >> "$LOG" 2>&1 9>&- || fail "hostapd didn't start"
	sleep 2
	alive $R/hostapd.pid || fail "hostapd ended"
	ip link set ap0 up
	ip addr add $IP/24 dev ap0
	for r in "udp --dport 67" "udp --dport 53" "tcp --dport 80"; do
		iptables -I INPUT -i ap0 -p $r -j ACCEPT
	done
	cat > $R/udhcpd.conf <<EOF
start $NET.10
end $NET.50
interface ap0
lease_file $R/udhcpd.leases
opt subnet 255.255.255.0
opt lease 3600
EOF
	[ "$3" = local ] || printf 'opt router %s\nopt dns %s\n' $IP $IP >> $R/udhcpd.conf
	: > $R/udhcpd.leases
	start-stop-daemon -S -b -m -p $R/udhcpd.pid -x /bin/busybox -- udhcpd -f $R/udhcpd.conf 9>&-
	if [ "$3" != local ]; then
		echo "* $IP" > $R/dnsd.conf
		start-stop-daemon -S -b -m -p $R/dnsd.pid -x /bin/busybox -- dnsd -c $R/dnsd.conf -i $IP -t 10 9>&-
	fi
	echo "$ssid $psk $IP" > $R/state
	start-stop-daemon -S -b -m -p $R/guard.pid -x /bin/sh -- "$0" guard "${2:-0}" 9>&-
	exec 9>&-
	log "on: $ssid at $IP${3:+ ($3)}"
	echo "on $ssid $psk $IP"
	;;
stop)
	exec 9> $R/lock
	i=0
	while ! flock -n 9 && [ $i -lt 60 ]; do
		[ $i = 0 ] && log "stop (${2:-asked}): a start is under way: waiting for it"
		sleep 1
		i=$((i + 1))
	done
	exec 9>&-
	stop_net "${2:-asked}"
	;;
status)
	if alive $R/hostapd.pid && [ -f $R/state ]; then
		echo "on $(cat $R/state) $(iw dev ap0 station dump 2>/dev/null | grep -c '^Station')"
	else
		echo "off"
	fi
	;;
wifi-apply)
	wifi_apply
	;;
guard)
	t0=$(date +%s)
	while sleep 2; do
		why=
		[ -f $R/state ] || exit 0
		[ "$2" != 0 ] && ! kill -0 "$2" 2>/dev/null && why="its app ended"
		alive $R/hostapd.pid || why="hostapd ended"
		pst=active
		if [ -S /var/run/cyberslate/powerd.sock ] && [ -x "$POWERD" ]; then
			pst=$("$POWERD" --cmd state 2>/dev/null)
		fi
		[ "$pst" = active ] || why="device sleeps"
		[ $(($(date +%s) - t0)) -ge $MAX_SECS ] && why="$((MAX_SECS / 60)) minutes"
		[ -n "$why" ] && { stop_net guard > /dev/null; log "the guard stopped it: $why"; exit 0; }
	done
	;;
test)
	r=$(sh "$0" start 0 local)
	log "test: $r"
	sp=
	if [ -n "$3" ] && [ "${r%% *}" = on ]; then
		M=${CASHU_TEST_MINT:-https://testnut.cashu.space}
		K=${CASHU_TEST_PUBKEY:-020000000000000000000000000000000000000000000000000000000000000001}
		CYBERSLATE_DIR="$D" "$D/bin/cyberslate" cashu-receive-serve 80 "$M" "$3" "$K" >> "$LOG" 2>&1 &
		sp=$!
		log "test: cashu-receive-serve for $3 sat (pid $sp)"
	fi
	n=0
	while [ "$n" -lt "${2:-90}" ]; do
		sleep 5
		n=$((n + 5))
		log "test: ${n} s: $(ip neigh show dev ap0 2>/dev/null | awk '/lladdr/ {printf "%s ", $1}')"
	done
	[ -n "$sp" ] && kill "$sp" 2>/dev/null
	sh "$0" stop "the test's end" > /dev/null
	log "test: over"
	;;
*)
	echo "usage: hostnet.sh start [OWNER_PID [local]] | stop | status | test [SECS [AMOUNT]]" >&2
	exit 2
	;;
esac
