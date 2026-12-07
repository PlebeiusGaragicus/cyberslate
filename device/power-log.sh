#!/bin/sh
# power-log.sh start|stop|status — the Kindle Basic 2024's battery against what's on (2026-11-06, the user: measure
# Wi-Fi's draw over a day of normal use before deciding when Wi-Fi turns on/off; NOTES 2026-11-06).
# Every 10 s while awake: the fuel gauge's current (bd71827, µA); every 60 s one line to logs/power.txt:
#   TIME STATE CAP% CHARGE_mAh mA_MEAN mA_MIN mA_MAX mV | wifi=wirelessEnable/cmState rx+tx_KB | bt=BTstate |
#   app=the rossini app up | tts=rossini-tts CPU ticks this minute (playing ≈ 1000+) | ssh=0/1 | CHARGING
# Asleep, the loop is frozen with everything else: a gap between lines = asleep, and CHARGE across it its drain.
# Started by hand (SSH), never at boot (the pid file is in /var/run, gone on a reboot); stops itself after 48 h.
D=/mnt/us/rossini
LOG=$D/logs/power.txt
PIDF=/var/run/rossini-power-log.pid
B=/sys/class/power_supply/bd71827_bat
MAX_S=$((48 * 3600))

running() { p=$(cat $PIDF 2>/dev/null) && [ -n "$p" ] && kill -0 "$p" 2>/dev/null; }

loop() {
	echo "# $(date '+%F %T') start. TIME STATE CAP% CHARGE_mAh mA_mean mA_min mA_max mV | wifi | bt | app | tts | ssh | status" >> $LOG
	t0=$(date +%s); prev_net=-1; prev_tts=-1; n=0; sum=0; lo=0; hi=0; last=$(date +%s)
	while [ $(($(date +%s) - t0)) -lt $MAX_S ]; do
		c=$(cat $B/current_now 2>/dev/null); c=${c:-0}; c=$((c / -1000))   # mA drawn (negative = charging)
		if [ $n -eq 0 ]; then lo=$c; hi=$c; fi
		[ $c -lt $lo ] && lo=$c; [ $c -gt $hi ] && hi=$c
		sum=$((sum + c)); n=$((n + 1))
		now=$(date +%s)
		if [ $((now - last)) -ge 60 ]; then
			gap=""; [ $((now - last)) -ge 90 ] && gap=" (asleep/away $((now - last - 10)) s)"
			st=$(lipc-get-prop -s com.lab126.powerd state 2>/dev/null)
			we=$(lipc-get-prop com.lab126.cmd wirelessEnable 2>/dev/null)
			cm=$(lipc-get-prop -s com.lab126.wifid cmState 2>/dev/null)
			bt=$(lipc-get-prop com.lab126.btfd BTstate 2>/dev/null)
			net=$(awk '/wlan0:/ { sub(/.*:/, ""); print int(($1 + $9) / 1024) }' /proc/net/dev)
			net=${net:-0}; dn=0; [ $prev_net -ge 0 ] && [ $net -ge $prev_net ] && dn=$((net - prev_net)); prev_net=$net
			ap=$(cat /tmp/rossini-app.pid 2>/dev/null); app=-
			[ -n "$ap" ] && [ -d /proc/$ap ] && app=$(tr '\0' ' ' < /proc/$ap/cmdline | awk '{ print $2 }')
			tp=$(pidof rossini-tts | awk '{ print $1 }'); tts=-
			if [ -n "$tp" ]; then
				tk=$(awk '{ print $14 + $15 }' /proc/$tp/stat 2>/dev/null); tk=${tk:-0}
				tts=0; [ $prev_tts -ge 0 ] && [ $tk -ge $prev_tts ] && tts=$((tk - prev_tts)); prev_tts=$tk
			else prev_tts=-1; fi
			sp=$(cat /var/run/kssh.pid 2>/dev/null); ssh=0; [ -n "$sp" ] && kill -0 "$sp" 2>/dev/null && ssh=1
			echo "$(date '+%F %T') $st $(cat $B/capacity)% $(($(cat $B/charge_now) / 1000)) $((sum / n)) $lo $hi $(($(cat $B/voltage_now) / 1000)) | wifi=$we/$cm ${dn}KB | bt=$bt | app=$app | tts=$tts | ssh=$ssh | $(cat $B/status)$gap" >> $LOG
			n=0; sum=0; last=$now
		fi
		sleep 10
	done
	echo "# $(date '+%F %T') stopped after 48 h" >> $LOG
	rm -f $PIDF
}

case "$1" in
start)
	if running; then echo "already running ($(cat $PIDF))"; exit 0; fi
	mkdir -p $D/logs
	start-stop-daemon -S -b -m -p $PIDF -x /bin/sh -- "$0" loop
	echo "started: $LOG" ;;
loop) loop ;;
stop)
	if running; then kill "$(cat $PIDF)"; rm -f $PIDF; echo "# $(date '+%F %T') stopped" >> $LOG; echo stopped; else echo "not running"; fi ;;
status|"")
	if running; then echo "running ($(cat $PIDF))"; else echo "not running"; fi
	tail -3 $LOG 2>/dev/null ;;
esac
