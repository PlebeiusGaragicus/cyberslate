#!/bin/sh
# hostnet.sh — runs the Kindle's own Wi-Fi access point so a phone can connect directly without a shared network.
# Deployed as /mnt/us/cyberslate/hostnet.sh.
#
#   hostnet.sh start [OWNER_PID]   → "on SSID PSK IP", or "fail WHY". Leaves normal Wi-Fi: stops Amazon's wifid and
#                                   wpa_supplicant (upstart wifid, wifis), switches the driver to AP mode (`A` to
#                                   /dev/wmtWifi: creates ap0 beside wlan0), starts hostapd (cyberslate/bin/hostapd,
#                                   WPA2, fresh random password each time) on ap0, assigns IP on ap0, runs udhcpd
#                                   for the phone, and runs BusyBox dnsd answering every name with IP (so the phone's
#                                   captive-portal check opens our page automatically).
#   hostnet.sh start OWNER_PID local → same network without router, DNS, or dnsd: the phone sees no internet on
#                                   Wi-Fi ("No Internet Connection") and keeps cellular active alongside it.
#                                   OWNER_PID 0: no owner watch. HOSTNET_PSK sets a fixed password (tests only).
#   hostnet.sh stop                → waits for any start in progress (≤ 60 s), then restores Wi-Fi (typically ~3 s):
#                                   stops hostapd, udhcpd, dnsd; writes `S` to /dev/wmtWifi (removes ap0; a harmless
#                                   p2p0 may remain); starts wifis + wifid and waits for CONNECTED (falling back to
#                                   restarting wifim, then cycling the radio). Restarts kmdns if it was running
#                                   (its socket drops with Wi-Fi) and restores airplane mode if it was on.
#   hostnet.sh status              → "on SSID PSK IP STATIONS" or "off"
#   hostnet.sh wifi-apply          → applies Web Config's queued Wi-Fi networks in wifid (also run at every stop)
#
# It never stays on by mistake: a guard (`hostnet.sh guard OWNER_PID`, detached) stops it when OWNER_PID ends, when
# the Kindle starts to sleep (powerd not active), if hostapd dies, or after MAX_SECS. Nothing of it survives a restart
# (all in RAM: /var/run/hostnet); a 40 s power hold is the last resort.
# BusyBox ash. Log: /mnt/us/cyberslate/logs/hostnet.txt.
D=/mnt/us/cyberslate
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
	# Serialize stop_net: the guard and an explicit stop can race (e.g. when the owner exits as stop is requested),
	# which would otherwise leave kmdns stopped without restarting. Remove `state` first so the guard exits, and
	# close the lock fd (8>&-) in spawned children so they don't hold it.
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
	if [ -S /var/run/cyberslate/netd.sock ] && [ -x /mnt/us/cyberslate/bin/cyberslate-netd ]; then
		want=$(cat $R/wireless 2>/dev/null)
		if [ "$want" = 0 ]; then
			/mnt/us/cyberslate/bin/cyberslate-netd --cmd ap-resume 0 > /dev/null 2>&1
			log "back: Wi-Fi off, as it was (cyberslate-netd)"
		else
			/mnt/us/cyberslate/bin/cyberslate-netd --cmd ap-resume 1 > /dev/null 2>&1
			i=0; s=
			while [ $i -lt 30 ]; do
				s=$(/mnt/us/cyberslate/bin/cyberslate-netd --cmd state 2>/dev/null)
				[ "$s" = CONNECTED ] && break
				sleep 2; i=$((i + 2))
			done
			log "back: Wi-Fi $s after ${i} s (cyberslate-netd)"
		fi
	else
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
	P=${CYBERSLATE_SECRETS:-/var/local/cyberslate}/wifi-pending
	[ -f "$P" ] || return 0
	while IFS="	" read -r e m k; do
		[ -n "$e" ] || continue
		if [ -S /var/run/cyberslate/netd.sock ] && [ -x /mnt/us/cyberslate/bin/cyberslate-netd ]; then
			tf="${CYBERSLATE_SECRETS:-/var/local/cyberslate}/.wifi-add.$$"
			(umask 077; printf '%s\n%s\n%s\n' "$e" "$([ "$m" = none ] && echo 0 || echo 1)" "$k" > "$tf")
			if /mnt/us/cyberslate/bin/cyberslate-netd --cmd add-file "$tf" > /dev/null 2>&1; then log "wifi: \"$e\" saved (cyberslate-netd)"
			else rm -f "$tf"; log "wifi: \"$e\" NOT saved (cyberslate-netd)"; fi
		else
			if [ "$m" = none ]; then
				h="{ essid = \"$e\", secured = \"no\", store_nw_user_pref = (1) }"
			else
				h="{ essid = \"$e\", secured = \"yes\", smethod = \"$m\", psk = \"$k\", store_nw_user_pref = (1) }"
			fi
			if echo "$h" | lipc-hash-prop com.lab126.wifid createProfile > /dev/null 2>&1; then log "wifi: \"$e\" saved"
			else log "wifi: \"$e\" NOT saved"; fi
		fi
	done < "$P"
	rm -f "$P"
}

# Kill any stray hostapd, udhcpd, or dnsd of ours without a pid file (a stray process can keep holding the start
# lock and cause "fail busy"). Identified by command line naming $R or /tmp/ap/.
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
	m=$(sed -n 's/^mode=//p' "${RADIO_CONF:-/mnt/us/cyberslate/config/radio.conf}" 2>/dev/null)
	if [ -n "$m" ]; then log "start refused: $m holds Wi-Fi off"; echo "fail $m holds Wi-Fi off"; exit 1; fi
	if alive $R/hostapd.pid && [ -f $R/state ]; then echo "on $(cat $R/state)"; exit 0; fi
	[ -x $HOSTAPD ] || { echo "fail no hostapd"; exit 1; }
	[ -c /dev/wmtWifi ] || { echo "fail no AP mode (/dev/wmtWifi)"; exit 1; }
	# Wait for any stop still under way so a quick stop-then-start cannot overlap with Wi-Fi teardown and clobber the
	# new network's files.
	exec 8> $R/stoplock
	flock 8
	exec 8>&-
	strays   # (left by an earlier run: one of them could hold the lock)
	exec 9> $R/lock
	flock -n 9 || { echo "fail busy"; exit 1; }
	if [ -S /var/run/cyberslate/netd.sock ] && [ -x /mnt/us/cyberslate/bin/cyberslate-netd ]; then
		w=$(/mnt/us/cyberslate/bin/cyberslate-netd --cmd radio 2>/dev/null)
		echo "${w:-1}" > $R/wireless
		if [ "$w" = 0 ]; then
			/mnt/us/cyberslate/bin/cyberslate-netd --cmd on > /dev/null 2>&1
			i=0
			while [ $i -lt 20 ] && ! ip link show wlan0 > /dev/null 2>&1; do sleep 1; i=$((i + 1)); done
		fi
		mac=$(tr -d ':' < /sys/class/net/wlan0/address 2>/dev/null | tr 'a-f' 'A-F')
		ssid="CyberSlate-$(echo "$mac" | tail -c 5)"
		psk=$(tr -dc 'abcdefghjkmnpqrstuvwxyz23456789' < /dev/urandom 2>/dev/null | head -c 10)
		[ -n "$HOSTNET_PSK" ] && psk=$HOSTNET_PSK   # (tests only)
		[ ${#psk} -ge 8 ] || fail "no random password"
		log "start: $ssid for ${2:-no owner} (cyberslate-netd)"
		/mnt/us/cyberslate/bin/cyberslate-netd --cmd ap-pause > /dev/null 2>&1
		sleep 1
	else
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
	fi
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
stop)   # Wait for any start holding the lock (otherwise closing immediately after start leaves the network up).
	# Release before stop_net so a restarted kmdns does not inherit the lock and block later starts with "fail busy".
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
		pst=$([ -S /var/run/cyberslate/powerd.sock ] && [ -x /mnt/us/cyberslate/bin/cyberslate-powerd ] && /mnt/us/cyberslate/bin/cyberslate-powerd --cmd state 2>/dev/null || lipc-get-prop -s com.lab126.powerd state 2>/dev/null)
		[ "$pst" = active ] || why="the Kindle sleeps"
		[ $(($(date +%s) - t0)) -ge $MAX_SECS ] && why="$((MAX_SECS / 60)) minutes"
		[ -n "$why" ] && { stop_net guard > /dev/null; log "the guard stopped it: $why"; exit 0; }
	done
	;;
test)   # SSH-safe AP test: start local AP (and optional receive page when AMOUNT is given), watch SECS (default 90), stop
	r=$(sh "$0" start 0 local)
	log "test: $r"
	sp=
	if [ -n "$3" ] && [ "${r%% *}" = on ]; then
		D=${CYBERSLATE_DIR:-/mnt/us/cyberslate}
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
