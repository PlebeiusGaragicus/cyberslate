#!/bin/sh
# sshd.sh — standalone Dropbear SSH server on Wi-Fi for the CyberSlate (Kindle Basic 2024).
#
#   sh /mnt/us/sshd/sshd.sh start|stop|toggle|ip   (toggle: on if off, off if on; custom name: $DIR/name, default cyberslate-xxxx)
#   sh /mnt/us/sshd/sshd.sh button   (internal) the power-button watcher started by `start`
#   KSSH_IDLE=SECS sh /mnt/us/sshd/sshd.sh start   also stops after SECS with no SSH login (`watch`, below)
#
# Lives in /mnt/us/sshd/ with dropbearmulti and authorized_keys.
# Called by the CyberSlate's SSH screen and status panel (and by standalone Library scriptlets).
#
# Rules:
#   - public-key login only (password login is compiled out of this dropbear)
#   - port 2222, opened in the firewall only while sshd runs
#   - turns Wi-Fi on if there's no address yet (com.lab126.cmd wirelessEnable 1; waits ≤ 20 s)
#   - keeps the Kindle awake while it runs, and stops itself after 2 hours
#   - sleeping turns it off: the keep-awake hold (preventScreenSaver) makes powerd ignore the
#     power button, so a watcher listens for the HAL's event instead (a udev rule,
#     /lib/udev/bin/notifyUserTrigger, sends `com.lab126.hal powerButtonPressed` for the PMIC's
#     key): a tap while awake stops SSH and presses for powerd, so the Kindle sleeps (and our
#     apps close). A press that woke the Kindle only stops SSH.
#     A hold is left to Amazon (its restart menu): pwrkey tells a tap from a hold (sshd/pwrkey.c).
#     While Podcasts or Audiobooks plays on its sleep screen, /var/run/cyberslate/powerkey holds its pid:
#     the tap belongs to the player (SSH stays on), and stopping SSH leaves the keep-awake hold intact.
#   - mDNS discovery as cyberslate-xxxx.local (NAME, from /proc/usid): kmdns runs with SSH and
#     answers for that name only; UDP 5353 is opened in the firewall only while it runs
#   - nothing runs at boot
#   - "Back on after sleep": while /mnt/us/sshd/on-wake exists, rossini's sleep daemon
#     (cyberslate/src/system/sleepscreen.c) runs `KSSH_IDLE=600 sshd.sh start` at every wake (outOfScreenSaver).
#     With KSSH_IDLE set, the watchdog stops SSH after KSSH_IDLE seconds with no login (so an accidental wake
#     costs minutes awake, not 2 hours), and still enforces the 2 h cap.
#   - Resume after sleep: if SSH was on when the Kindle went to sleep, it returns on wake. A stop for sleep
#     (power-button tap while awake, or `KSSH_SLEEP=1 sshd.sh stop` from a paused player) leaves $RESUME in RAM;
#     rossini's sleep daemon restarts SSH on wake with KSSH_IDLE=600 and removes $RESUME. Any start or plain
#     stop removes $RESUME.
#   - "Stay on": while $DIR/stay-on exists, the watchdog does not auto-stop SSH at 2 h or KSSH_IDLE (checked
#     dynamically so toggling works on a running SSH), and rossini's sleep daemon starts SSH on every wake and
#     at startup. The power button still sleeps the Kindle. Stay on holds the Kindle awake only while a login is
#     active or was seen in the last 30 min (releasing preventScreenSaver otherwise while SSH keeps running), and
#     turns itself off (stopping SSH) after 24 h with no login. The watchdog checks every 30 s for an active
#     dropbear child or a change in dropbear's reaped-children CPU ticks (/proc/PID/stat fields 16-17, catching
#     short commands) and updates $LASTLOGIN.
# Host keys: /var/local/kssh (persisted across runs so known_hosts stays valid).
# Log + status (readable over MTP): /mnt/us/sshd/ssh.txt and /mnt/us/sshd/STATUS.txt.
#
# Written for minimal BusyBox (no --list, no stat): the watchdog detaches with whichever of
# start-stop-daemon, setsid, or nohup is available.

DIR=/mnt/us/sshd
DB=$DIR/dropbearmulti
PORT=2222
# Default mDNS name: /mnt/us/sshd/name (a-z 0-9 -, override), else cyberslate-xxxx from /proc/usid, else cyberslate
NAME=
[ -s $DIR/name ] && NAME=$(head -c 40 $DIR/name | tr -cd 'a-z0-9-')
if [ -z "$NAME" ] && [ -r /proc/usid ]; then
	USID=$(tr -cd 'A-Za-z0-9' < /proc/usid | tr 'A-Z' 'a-z')
	[ ${#USID} -ge 4 ] && NAME="cyberslate-${USID#${USID%????}}"
fi
[ -z "$NAME" ] && NAME=cyberslate
MDNSPID=/var/run/kmdns.pid
HOSTKEYS=/var/local/kssh
AUTHDIRS="/var/run/kssh /dev/kssh"
PIDFILE=/var/run/kssh.pid
WDPID=/var/run/kssh-watchdog.pid
BTNPID=/var/run/kssh-button.pid
STARTED=/var/run/kssh.started
RESUME=/var/run/kssh.resume   # SSH stopped for a sleep: back at the wake (rossini's sleepscreen.c)
IDLEFILE=/var/run/kssh.idle   # KSSH_IDLE's seconds while that SSH runs (the app shows it)
STAY=$DIR/stay-on             # "Stay on": no stop by itself while it exists
LASTLOGIN=$DIR/last-login     # the last login seen, an epoch (on the storage: Stay on's 24 h outlive a restart)
RECENT_SECS=1800              # Stay on holds the Kindle awake while a login was this recent
STAY_OFF_SECS=86400           # … and goes by itself after this long with no login
STATUS=$DIR/STATUS.txt
LOG=$DIR/ssh.txt
MAX_SECS=7200
CARD_SECS=20
FBINK=/mnt/us/libkh/bin/fbink
FONTS=/usr/java/lib/fonts

note() { echo "$1"; echo "$(date '+%F %T') $1" >> "$LOG"; }

# card TITLE LINE... — full-screen message drawn with fbink (the scriptlet uses
# "# DontUseFBInk", so its own output isn't shown), then uncard repaints Amazon's
# UI (sh_integration also does that when the scriptlet exits).
card() {
	[ -x "$FBINK" ] || return
	t=$1; shift
	$FBINK -q -k -b
	$FBINK -q -b -t regular=$FONTS/Bookerly-Bold.ttf,size=20,top=150,left=90,right=90 "$t"
	top=330
	for line in "$@"; do
		case "$line" in
		"##"*) $FBINK -q -b -t regular=$FONTS/Bookerly-Bold.ttf,size=15,top=$top,left=90,right=90 "${line#\#\#}"; top=$((top + 100)) ;;
		"") top=$((top + 62)) ;;
		*) $FBINK -q -b -t regular=$FONTS/Bookerly-Regular.ttf,bold=$FONTS/Bookerly-Bold.ttf,size=10,top=$top,left=90,right=90,format "$line"; top=$((top + 62)) ;;
		esac
	done
	$FBINK -q -s -W GC16
}
uncard() { /usr/bin/xrefresh -d :0.0 2>/dev/null; }

# keep_awake 0|1 — hold the Kindle awake while sshd runs (under cyberslate-powerd, CyberSlate's awake.c owns idle sleep)
pd_state() {
	if [ -S /var/run/cyberslate/powerd.sock ] && [ -x /mnt/us/cyberslate/bin/cyberslate-powerd ]; then
		/mnt/us/cyberslate/bin/cyberslate-powerd --cmd state 2>/dev/null
	else
		lipc-get-prop -s com.lab126.powerd state 2>/dev/null
	fi
}
keep_awake() {
	[ -S /var/run/cyberslate/powerd.sock ] && return 0
	lipc-set-prop com.lab126.powerd preventScreenSaver "$1" 2>>"$LOG"
}

# powerkey_taken — rossini's Podcasts or Audiobooks holds the power button (and the same keep-awake hold) while it plays
POWERKEY=/var/run/cyberslate/powerkey
powerkey_taken() { [ -f $POWERKEY ] && kill -0 "$(cat $POWERKEY 2>/dev/null)" 2>/dev/null; }

# logged_in — is anyone connected? (dropbear forks a child per connection)
logged_in() { m=$(cat $PIDFILE 2>/dev/null); [ -n "$m" ] && ps -o ppid 2>/dev/null | grep -qx " *$m"; }

# Wi-Fi address: wlan0, else the first non-loopback IPv4 address
ipaddr() {
	a=$(ifconfig wlan0 2>/dev/null | sed -n 's/.*inet addr:\([0-9.]*\).*/\1/p')
	[ -n "$a" ] || a=$(ifconfig 2>/dev/null | sed -n 's/.*inet addr:\([0-9.]*\).*/\1/p' | grep -v '^127\.' | head -n 1)
	echo "$a"
}

# path_ok DIR — does every directory from DIR's parent up to / pass dropbear's
# check (owned by root, not writable by group or others)? Uses ls -ldnL, not stat.
path_ok() {
	p=${1%/*}
	while :; do
		[ -n "$p" ] || p=/
		set -- $(ls -ldnL "$p" 2>/dev/null)   # -L: judge where a symlink points, as dropbear does
		echo "  $p: $1 uid ${3:-?}" >> "$LOG"
		[ "$3" = 0 ] || return 1
		case "$1" in ?????w*|????????w*) return 1 ;; esac   # group or other may write
		[ "$p" = / ] && return 0
		p=${p%/*}
	done
}

# detach PIDFILE CMD... — run a command that outlives this scriptlet, its pid in PIDFILE
detach() {
	pf=$1; shift
	if command -v start-stop-daemon >/dev/null 2>&1; then
		prog=$1; shift
		start-stop-daemon -S -b -m -p "$pf" -x "$prog" -- "$@" 2>>"$LOG" && return
		set -- "$prog" "$@"
	fi
	if command -v setsid >/dev/null 2>&1; then
		setsid "$@" </dev/null >/dev/null 2>&1 &
	else
		nohup "$@" </dev/null >/dev/null 2>&1 &
	fi
	echo $! > "$pf"
}

stop_sshd() {
	[ -f $PIDFILE ] && kill "$(cat $PIDFILE)" 2>/dev/null
	rm -f $PIDFILE $STARTED $IDLEFILE
	[ -f $WDPID ] && [ "$(cat $WDPID)" != "$KSSH_WATCHDOG" ] && kill "$(cat $WDPID)" 2>/dev/null
	rm -f $WDPID
	[ -f $BTNPID ] && [ "$(cat $BTNPID)" != "$KSSH_BUTTON" ] && kill "$(cat $BTNPID)" 2>/dev/null
	rm -f $BTNPID
	[ -f $MDNSPID ] && kill "$(cat $MDNSPID)" 2>/dev/null
	killall kmdns 2>/dev/null   # (and any its pid file lost: they run only with SSH)
	rm -f $MDNSPID
	while iptables -D INPUT -p tcp --dport $PORT -j ACCEPT 2>/dev/null; do :; done
	while iptables -D INPUT -p udp --dport 5353 -j ACCEPT 2>/dev/null; do :; done
	powerkey_taken || keep_awake 0
	echo "stopped $(date)" > "$STATUS"
}

start_sshd() {
	# Boondocking, No emissions (the CyberSlate's radio.c, config/radio.conf): SSH needs Wi-Fi, which they hold off
	m=$(sed -n 's/^mode=//p' "${RADIO_CONF:-/mnt/us/cyberslate/config/radio.conf}" 2>/dev/null)
	if [ -n "$m" ]; then note "Not started: $m holds Wi-Fi off (Utilities > Power)."; return 1; fi
	stop_sshd
	rm -f $RESUME
	echo "--- start $(date)" >> "$LOG"
	[ -x $DB ] || chmod +x $DB 2>/dev/null
	if [ ! -s $DIR/authorized_keys ]; then note "No keys in $DIR/authorized_keys."; return 1; fi
	ip=$(ipaddr)
	if [ -z "$ip" ]; then   # Wi-Fi on (airplane mode off), or nudge wifid/netd if radio is already on but idle
		if [ -S /var/run/cyberslate/netd.sock ] && [ -x /mnt/us/cyberslate/bin/cyberslate-netd ]; then
			if [ "$(/mnt/us/cyberslate/bin/cyberslate-netd --cmd radio 2>/dev/null)" != 1 ]; then
				note "Turning Wi-Fi on (cyberslate-netd)."
				/mnt/us/cyberslate/bin/cyberslate-netd --cmd on >>"$LOG" 2>&1
			else
				note "Wi-Fi on but disconnected; requesting connection (cyberslate-netd)."
				/mnt/us/cyberslate/bin/cyberslate-netd --cmd ensure >>"$LOG" 2>&1
			fi
			i=0
			while [ $i -lt 20 ] && [ -z "$ip" ]; do
				sleep 1
				[ "$i" = 6 ] && /mnt/us/cyberslate/bin/cyberslate-netd --cmd ensure >>"$LOG" 2>&1
				ip=$(ipaddr); i=$((i + 1))
			done
		else
			if [ "$(lipc-get-prop -i com.lab126.cmd wirelessEnable 2>/dev/null)" != 1 ]; then
				note "Turning Wi-Fi on."
				lipc-set-prop -i com.lab126.cmd wirelessEnable 1 2>>"$LOG"
			else
				note "Wi-Fi on but disconnected; requesting connection."
				lipc-set-prop -s com.lab126.cmd ensureConnection wifi 2>>"$LOG"
			fi
			i=0
			while [ $i -lt 20 ] && [ -z "$ip" ]; do
				sleep 1
				[ "$i" = 6 ] && lipc-set-prop -s com.lab126.cmd ensureConnection wifi 2>>"$LOG"
				ip=$(ipaddr); i=$((i + 1))
			done
		fi
	fi
	[ -n "$ip" ] || note "Warning: no Wi-Fi address yet. Starting anyway."

	mkdir -p $HOSTKEYS && chmod 700 $HOSTKEYS
	[ -f $HOSTKEYS/ed25519 ] || $DB dropbearkey -t ed25519 -f $HOSTKEYS/ed25519 >>"$LOG" 2>&1

	AUTHDIR=
	for d in $AUTHDIRS; do
		echo "checking $d for dropbear:" >> "$LOG"
		if path_ok "$d"; then AUTHDIR=$d; break; fi
	done
	if [ -z "$AUTHDIR" ]; then note "No safe directory for the SSH keys (see $LOG)."; return 1; fi
	echo "keys in $AUTHDIR" >> "$LOG"
	mkdir -p $AUTHDIR && chmod 700 $AUTHDIR
	tr -d '\r' < $DIR/authorized_keys > $AUTHDIR/authorized_keys
	chmod 600 $AUTHDIR/authorized_keys

	# -s no passwords, -g no root password, -D keys dir, -r host key, -p port,
	# -P pidfile, -K 30 keepalive. dropbear forks into the background itself.
	$DB dropbear -s -g -D $AUTHDIR -r $HOSTKEYS/ed25519 -p $PORT -P $PIDFILE -K 30 >>"$LOG" 2>&1
	sleep 1
	if [ ! -f $PIDFILE ]; then note "dropbear failed to start (see $LOG)."; return 1; fi

	iptables -I INPUT -p tcp --dport $PORT -j ACCEPT 2>>"$LOG"
	if [ -x $DIR/kmdns ]; then   # NAME.local for the Mac (mDNS: multicast UDP 5353)
		iptables -I INPUT -p udp --dport 5353 -j ACCEPT 2>>"$LOG"
		# Ensure only one responder runs: clear any orphaned kmdns whose pid file was overwritten by rapid restarts
		killall kmdns 2>/dev/null
		detach $MDNSPID $DIR/kmdns $NAME "$LOG"
	fi
	keep_awake 1
	# the watchers run from a RAM copy (/var is tmpfs: nothing held open on the storage)
	cp $DIR/sshd.sh /var/run/kssh-button.sh
	# Watchdog: enforces MAX_SECS (or KSSH_IDLE with no login), records logins, and applies Stay on rules;
	# detached so it survives the scriptlet runner
	[ -n "$KSSH_IDLE" ] && echo "$KSSH_IDLE" > $IDLEFILE
	detach $WDPID /bin/sh /var/run/kssh-button.sh watch "${KSSH_IDLE:-0}"
	# Power-button watcher (Amazon's powerd only: preventScreenSaver hides the button from powerd).
	# Under cyberslate-powerd, CyberSlate owns the power button directly (Power Menu, player sleep screen, sleep).
	[ -n "$KSSH_NO_BUTTON" ] || [ -S /var/run/cyberslate/powerd.sock ] || detach $BTNPID /bin/sh /var/run/kssh-button.sh button

	date +%s > $STARTED
	fp=$($DB dropbearkey -y -f $HOSTKEYS/ed25519 2>/dev/null | sed -n 's/^Fingerprint: //p')
	{
		echo "running since $(date)"
		echo "ip: ${ip:-no Wi-Fi!}"
		[ -x $DIR/kmdns ] && echo "name: $NAME.local"
		echo "port: $PORT"
		echo "host key: $fp"
		echo "connect: ssh -p $PORT root@${ip}"
		if [ -f $STAY ]; then echo "auto-stop: never (Stay on)"
		else echo "auto-stop: after 2 h${KSSH_IDLE:+, or $((KSSH_IDLE / 60)) min with no login}"; fi
	} > "$STATUS"
	if [ -f $STAY ]; then note "SSH on ${ip:-(no Wi-Fi!)} port $PORT. Stays awake and stays on (Stay on: $STAY)."
	else note "SSH on ${ip:-(no Wi-Fi!)} port $PORT. Stays awake, stops itself after 2 h${KSSH_IDLE:+ or $((KSSH_IDLE / 60)) min with no login (started by a wake: sshd/on-wake)}."; fi
	note "Host key: $fp"
	if [ -n "$KSSH_CARD" ]; then
		card "SSH" "On your Mac:" "" "##ssh -p $PORT root@${ip:-?}" "Key-only (the project key). The Kindle stays" "awake; SSH stops itself after 2 hours." "To stop sooner: \"SSH: stop\"." "" "Host key: $fp" "" "Back to the Library in $CARD_SECS seconds."
		sleep $CARD_SECS; uncard
	fi
}

case "$1" in
start) start_sshd ;;
stop)
	running=; [ -f $PIDFILE ] && kill -0 "$(cat $PIDFILE)" 2>/dev/null && running=1
	stop_sshd; rm -f $RESUME
	[ -n "$KSSH_SLEEP" ] && [ -n "$running" ] && touch $RESUME   # (for a sleep: back at the wake)
	note "SSH stopped."
	if [ -n "$KSSH_CARD" ]; then card "SSH" "Stopped." "" "Back to the Library in 3 seconds."; sleep 3; uncard; fi
	;;
ip) ipaddr ;;
toggle)   # on if off, off if on
	if [ -f $PIDFILE ] && kill -0 "$(cat $PIDFILE)" 2>/dev/null; then exec sh $DIR/sshd.sh stop; else exec sh $DIR/sshd.sh start; fi
	;;
watch)   # (internal) the watchdog: $2 = KSSH_IDLE's seconds (0: none). Every 30 s: a login seen → $LASTLOGIN; Stay on:
	# nothing stops SSH, its hold on powerd only while a login is recent, and after STAY_OFF_SECS with none it goes (SSH
	# too); else: stopped after MAX_SECS, or after $2 with no login. Times are the wall clock's (a sleep in between counts)
	n=${2:-0}; t0=$(date +%s); quiet0=$t0; cpu=; held=1
	[ -s $LASTLOGIN ] || echo "$t0" > $LASTLOGIN   # (none yet: Stay on's 24 h count from now, not from its own date)
	while [ -f $PIDFILE ]; do
		sleep 30
		now=$(date +%s); m=$(cat $PIDFILE 2>/dev/null)
		c=$(cut -d' ' -f16,17 /proc/$m/stat 2>/dev/null)
		if logged_in || { [ -n "$cpu" ] && [ "$c" != "$cpu" ]; }; then echo "$now" > $LASTLOGIN; quiet0=$now; fi
		cpu=$c
		if [ -f $STAY ]; then
			last=$(cat $LASTLOGIN 2>/dev/null); since=$(date -r $STAY +%s 2>/dev/null || echo $now)
			[ "${last:-0}" -gt "$since" ] 2>/dev/null && since=$last
			if [ $((now - since)) -ge $STAY_OFF_SECS ]; then
				rm -f $STAY
				note "Stay on switched off by itself: no SSH login for $(((now - since) / 3600)) h. SSH stopped."
				KSSH_WATCHDOG=$$ stop_sshd; break
			fi
			if [ "${last:-0}" -gt $((now - RECENT_SECS)) ] 2>/dev/null; then
				[ $held = 1 ] || { held=1; keep_awake 1; note "Stay on: a login: the Kindle held awake again."; }
			elif [ $held = 1 ]; then
				held=0; powerkey_taken || keep_awake 0
				note "Stay on: no login for $((RECENT_SECS / 60)) min: SSH stays on, the Kindle may sleep."
			fi
			t0=$now; quiet0=$now; continue
		fi
		[ $held = 1 ] || { held=1; keep_awake 1; }   # (Stay on switched off by hand: SSH's own hold again)
		if [ $((now - t0)) -ge $MAX_SECS ]; then KSSH_WATCHDOG=$$ stop_sshd; note "SSH stopped (2 h)."; break; fi
		if [ "$n" -gt 0 ] && [ $((now - quiet0)) -ge "$n" ]; then
			KSSH_WATCHDOG=$$ stop_sshd; note "No SSH login for $((n / 60)) min: SSH stopped."; break
		fi
	done
	;;
button)
	# pwrkey's key device, by name: Basic bd71828-pwrkey (event0 default), PW4 bd71827-power, Oasis 3
	# max77796-key (snvs-powerkey never reports a press)
	if [ -z "$PWRKEY_DEV" ]; then
		k=$(awk '/^N: Name=/ { n = tolower($0) } /^H: Handlers=/ && n ~ /bd71828-pwrkey|bd71827-power|max77796-key/ {
			for (i = 2; i <= NF; i++) if ($i ~ /^event[0-9]+$/) { print $i; exit } }' /proc/bus/input/devices 2>/dev/null)
		[ -n "$k" ] && export PWRKEY_DEV=/dev/input/$k
	fi
	while [ -f $PIDFILE ]; do
		# exit 0 = event, 255 = 60 s timeout (5.19.6 prints nothing for a single event without -m, so check exit status).
		# A hold belongs to Amazon (restart menu), only a tap is ours: pwrkey tells them apart (for a hold, the HAL
		# event arrives ~4 s after the key press) and logs holds.
		if [ -x $DIR/pwrkey ]; then $DIR/pwrkey watch 60 >>"$LOG" 2>&1
		else lipc-wait-event -s 60 com.lab126.hal powerButtonPressed >/dev/null 2>&1; fi
		rc=$?
		if [ $rc -ne 0 ]; then [ $rc -eq 255 ] || sleep 5; continue; fi
		[ -f $PIDFILE ] || break
		if [ -S /var/run/cyberslate/powerd.sock ] || powerkey_taken; then echo "$(date '+%F %T') power button: CyberSlate's; SSH stays on" >> "$LOG"; continue; fi
		st=$(pd_state)
		if [ -S /var/run/cyberslate/powerd.sock ]; then held=0
		else held=$(lipc-get-prop com.lab126.powerd preventScreenSaver 2>/dev/null); fi
		back=; [ "$st" = active ] && back=", back at the wake"   # (going to sleep: on again at the wake; a press that woke it: off)
		echo "$(date '+%F %T') power button (state=$st, held=$held): SSH off$back" >> "$LOG"
		KSSH_BUTTON=$$ stop_sshd
		[ -n "$back" ] && touch $RESUME
		# awake and held: powerd ignored the press, so press for it; otherwise powerd already
		# handled it (a sleep, or this was the press that woke the Kindle)
		if [ "$st" = active ] && [ "$held" = 1 ]; then
			sleep 1
			[ "$(pd_state)" = active ] &&
				lipc-set-prop com.lab126.powerd powerButton 1 2>>"$LOG"
		fi
		break
	done
	rm -f $BTNPID
	;;
*) echo "usage: $0 start|stop|ip"; exit 2 ;;
esac
