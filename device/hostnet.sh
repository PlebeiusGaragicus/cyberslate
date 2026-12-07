#!/bin/sh
# hostnet.sh — the Kindle's own Wi-Fi network, for a phone to reach it directly (2026-11-12, the user: "connect
# **directly** to the device somehow... kindle <-> iPhone even without wifi available"; "pop off the home network to
# connect directly, that's perfect"; docs/proposal-webconfig.md). Deployed as /mnt/us/rossini/hostnet.sh.
#
#   hostnet.sh start [OWNER_PID]   → "on SSID PSK IP", or "fail WHY". The Kindle leaves its Wi-Fi: Amazon's wifid and
#                                   wpa_supplicant (upstart wifid, wifis) are stopped, the driver's AP mode made
#                                   (`A` to /dev/wmtWifi: an ap0 beside wlan0), hostapd (rossini/bin/hostapd, WPA2,
#                                   a new random password each time) on ap0, IP on ap0, udhcpd for the phone, and
#                                   BusyBox dnsd answering every name with IP (so the phone's captive-portal check
#                                   opens our page by itself).
#   hostnet.sh start OWNER_PID local → the same network with no router, no DNS and no dnsd handed out (Bitchit's
#                                   way, chit/hostnet.sh): the phone finds no internet on it ("No Internet
#                                   Connection") and keeps its cellular beside it. OWNER_PID 0: none. (2026-12-02,
#                                   docs/proposal-connect.md; HOSTNET_PSK: a fixed password, tests only.)
#   hostnet.sh stop                → (a start under way is waited for, ≤ 60 s) the way back (tested 2026-11-12: Wi-Fi
#                                   back in ~3 s): hostapd, udhcpd, dnsd
#                                   stopped, `S` to /dev/wmtWifi (ap0 gone; a p2p0 stays, harmless), wifis + wifid
#                                   started, CONNECTED awaited; if not, wifim restarted, then the radio off and on.
#                                   kmdns started again (its socket goes with the Wi-Fi) if it ran. Airplane mode
#                                   back on if it was on.
#   hostnet.sh status              → "on SSID PSK IP STATIONS" or "off"
#   hostnet.sh wifi-apply          → Web Config's queued Wi-Fi networks made in wifid (also at every stop)
#
# It never stays on by mistake: a guard (`hostnet.sh guard OWNER_PID`, detached) stops it when OWNER_PID ends, when
# the Kindle starts to sleep (powerd not active), if hostapd dies, or after MAX_SECS. Nothing of it survives a restart
# (all in RAM: /var/run/hostnet); a 40 s power hold is the last resort.
# BusyBox ash. Log: /mnt/us/rossini/logs/hostnet.txt.
D=/mnt/us/rossini
R=/var/run/hostnet
HOSTAPD=$D/bin/hostapd
IP=10.42.0.1
NET=10.42.0
MAX_SECS=1800
LOG=$D/logs/hostnet.txt
mkdir -p $R $D/logs
log() { echo "$(date '+%F %T') $*" >> $LOG; }
alive() { [ -f "$1" ] && kill -0 "$(cat "$1")" 2>/dev/null; }

stop_net() {
	# once: the guard and a stop come together (its owner ends as the stop is asked; 2026-12-02: both ran, and kmdns
	# was stopped and not started again: cyberslate.local gone until it was started by hand). As chit/hostnet.sh: a
	# lock, `state` removed first (the guard exits when it is gone), children don't keep the lock (8>&-)
	exec 8> $R/stoplock
	flock 8   # (waited for: the Kindle's BusyBox flock has no -w; the other stop is over in a minute at most)
	[ -f $R/state ] || [ -f $R/hostapd.pid ] || { exec 8>&-; echo "off"; return 0; }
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
	ip link show ap0 > /dev/null 2>&1 && echo S > /dev/wmtWifi && sleep 3
	ip link set wlan0 down
	iw dev wlan0 set type managed 2>/dev/null
	ip link set wlan0 up
	start wifis > /dev/null 2>&1
	start wifid > /dev/null 2>&1
	if [ "$(cat $R/wireless 2>/dev/null)" = 0 ]; then
		lipc-set-prop com.lab126.cmd wirelessEnable 0
		log "back: airplane mode, as it was"
	else
		i=0
		s=
		while [ $i -lt 45 ]; do
			s=$(lipc-get-prop -s com.lab126.wifid cmState 2>/dev/null)
			[ "$s" = CONNECTED ] && break
			sleep 3
			i=$((i + 3))
		done
		if [ "$s" != CONNECTED ]; then
			log "Wi-Fi not back in 45 s ($s): restart wifim"
			restart wifim > /dev/null 2>&1
			sleep 25
			s=$(lipc-get-prop -s com.lab126.wifid cmState 2>/dev/null)
			if [ "$s" != CONNECTED ]; then
				log "still not ($s): the radio off and on"
				echo 0 > /dev/wmtWifi
				sleep 2
				echo 1 > /dev/wmtWifi
				sleep 2
				restart wifim > /dev/null 2>&1
				sleep 25
				s=$(lipc-get-prop -s com.lab126.wifid cmState 2>/dev/null)
			fi
		fi
		log "back: Wi-Fi $s after ${i} s"
	fi
	if [ -f /var/run/kmdns.pid ] && kill "$(cat /var/run/kmdns.pid)" 2>/dev/null; then   # (its socket went with wlan0)
		i=0   # (gone before the start: start-stop-daemon starts nothing while the old one is still there)
		while [ $i -lt 5 ] && kill -0 "$(cat /var/run/kmdns.pid)" 2>/dev/null; do sleep 1; i=$((i + 1)); done
		nm=
		[ -s /mnt/us/sshd/name ] && nm=$(head -c 40 /mnt/us/sshd/name | tr -cd 'a-z0-9-')
		if [ -z "$nm" ] && [ -r /proc/usid ]; then
			id=$(tr -cd 'A-Za-z0-9' < /proc/usid | tr 'A-Z' 'a-z')
			[ ${#id} -ge 4 ] && nm="cyberslate-${id#${id%????}}"
		fi
		start-stop-daemon -S -b -m -p /var/run/kmdns.pid -x /mnt/us/sshd/kmdns -- "${nm:-cyberslate}" /mnt/us/sshd/ssh.txt 8>&-
	fi
	rm -f $R/wireless
	wifi_apply
	if [ "$1" != guard ] && alive $R/guard.pid; then kill "$(cat $R/guard.pid)" 2>/dev/null; fi
	rm -f $R/guard.pid
	exec 8>&-
	echo "off"
}

# Web Config's networks (the secrets folder's wifi-pending: "ESSID<TAB>SMETHOD<TAB>PSK" lines, SMETHOD wpa2 or none)
# made in Amazon's wifid as its own UI does (createProfile: essid, secured, smethod, psk), then the file removed
wifi_apply() {
	P=${ROSSINI_SECRETS:-/var/local/rossini}/wifi-pending
	[ -f "$P" ] || return 0
	while IFS="	" read -r e m k; do
		[ -n "$e" ] || continue
		if [ "$m" = none ]; then
			h="{ essid = \"$e\", secured = \"no\", store_nw_user_pref = (1) }"
		else
			h="{ essid = \"$e\", secured = \"yes\", smethod = \"$m\", psk = \"$k\", store_nw_user_pref = (1) }"
		fi
		if echo "$h" | lipc-hash-prop com.lab126.wifid createProfile > /dev/null 2>&1; then log "wifi: \"$e\" saved"
		else log "wifi: \"$e\" NOT saved"; fi
	done < "$P"
	rm -f "$P"
}

# any hostapd, udhcpd or dnsd of ours whose pid file is gone (2026-11-12: udhcpd's pidfile wasn't written; three were
# left from the tests, one holding the start's lock: "fail busy"): ours = its command line names $R or /tmp/ap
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
	# Boondocking, No emissions (radio.c; the CyberSlate's config/radio.conf): the radio stays off, whatever asks
	m=$(sed -n 's/^mode=//p' "${RADIO_CONF:-/mnt/us/rossini/config/radio.conf}" 2>/dev/null)
	if [ -n "$m" ]; then log "start refused: $m holds Wi-Fi off"; echo "fail $m holds Wi-Fi off"; exit 1; fi
	if alive $R/hostapd.pid && [ -f $R/state ]; then echo "on $(cat $R/state)"; exit 0; fi
	[ -x $HOSTAPD ] || { echo "fail no hostapd"; exit 1; }
	[ -c /dev/wmtWifi ] || { echo "fail no AP mode (/dev/wmtWifi)"; exit 1; }
	# a stop still under way is waited for (2026-12-02: Piggyback's Stop, then Start 3 s later: the start put the
	# network up while the stop was still bringing Wi-Fi back, and the Kindle ended on both at once, the stop's tail
	# having run over the new network's files)
	exec 8> $R/stoplock
	flock 8
	exec 8>&-
	strays   # (left by an earlier run: one of them could hold the lock)
	exec 9> $R/lock
	flock -n 9 || { echo "fail busy"; exit 1; }
	w=$(lipc-get-prop com.lab126.cmd wirelessEnable 2>/dev/null)
	echo "${w:-1}" > $R/wireless
	if [ "$w" = 0 ]; then   # (airplane mode: the radio on first; back off at the stop)
		lipc-set-prop com.lab126.cmd wirelessEnable 1
		i=0
		while [ $i -lt 20 ] && ! ip link show wlan0 > /dev/null 2>&1; do sleep 1; i=$((i + 1)); done
	fi
	mac=$(tr -d ':' < /sys/class/net/wlan0/address 2>/dev/null | tr 'a-f' 'A-F')
	ssid="CyberSlate-$(echo "$mac" | tail -c 5)"
	psk=$(tr -dc 'abcdefghjkmnpqrstuvwxyz23456789' < /dev/urandom 2>/dev/null | head -c 10)
	[ -n "$HOSTNET_PSK" ] && psk=$HOSTNET_PSK   # (tests only)
	[ ${#psk} -ge 8 ] || fail "no random password"
	log "start: $ssid for ${2:-no owner}"
	stop wifid > /dev/null 2>&1
	stop wifis > /dev/null 2>&1
	sleep 2
	echo A > /dev/wmtWifi || fail "AP mode refused"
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
	$HOSTAPD -B -P $R/hostapd.pid $R/hostapd.conf >> $LOG 2>&1 9>&- || fail "hostapd didn't start"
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
	: > $R/udhcpd.leases   # (empty: udhcpd reads the last session's leases back, and Piggyback takes a lease for a device that joined)
	start-stop-daemon -S -b -m -p $R/udhcpd.pid -x /bin/busybox -- udhcpd -f $R/udhcpd.conf 9>&-   # (its own pidfile: not written)
	if [ "$3" != local ]; then
		echo "* $IP" > $R/dnsd.conf
		start-stop-daemon -S -b -m -p $R/dnsd.pid -x /bin/busybox -- dnsd -c $R/dnsd.conf -i $IP -t 10 9>&-   # (an applet)
	fi
	echo "$ssid $psk $IP" > $R/state
	start-stop-daemon -S -b -m -p $R/guard.pid -x /bin/sh -- "$0" guard "${2:-0}" 9>&-
	exec 9>&-   # (the lock: only while starting; none of the above holds it)
	log "on: $ssid at $IP${3:+ ($3)}"
	echo "on $ssid $psk $IP"
	;;
stop)   # (a start under way, holding the lock, is waited for: Web Config closed a second after it opened left the
	# network up, the stop having found nothing yet: ticket #59, 2026-11-16. Let go before stop_net: kmdns's restart
	# would inherit the lock and every later start would be "fail busy")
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
wifi-apply)   # (Web Config on the home Wi-Fi: its queued networks, at the end)
	wifi_apply
	;;
guard)   # (internal) OWNER_PID 0: none
	t0=$(date +%s)
	while sleep 2; do
		why=
		[ -f $R/state ] || exit 0   # (being stopped already)
		[ "$2" != 0 ] && ! kill -0 "$2" 2>/dev/null && why="its app ended"
		alive $R/hostapd.pid || why="hostapd ended"
		[ "$(lipc-get-prop -s com.lab126.powerd state 2>/dev/null)" = active ] || why="the Kindle sleeps"
		[ $(($(date +%s) - t0)) -ge $MAX_SECS ] && why="$((MAX_SECS / 60)) minutes"
		[ -n "$why" ] && { stop_net guard > /dev/null; log "the guard stopped it: $why"; exit 0; }
	done
	;;
*)
	echo "usage: hostnet.sh start [OWNER_PID [local]] | stop | status" >&2
	exit 2
	;;
esac
