#!/bin/sh
# wnkit.sh — starts and stops wnkit (whitenoise/src/wnkit.c: White Noise through MDK's C interface, one client for
# its whole life) for cyberslate's White Noise screen (cyberslate/src/apps/messages/app_whitenoise.c), and over SSH. Runs as root.
#
#   wnkit.sh start         start wnkit (detached) unless it runs, and its memory guard; wait ≤ 45 s for its status.
#                          One that is "stopping" (sending what's left, ≤ 15 s) is waited for first, then a new one
#   wnkit.sh stop          SIGTERM (it sends what's still pending, ≤ 15 s, then closes MDK cleanly), SIGKILL after
#                          45 s; and the guard
#   wnkit.sh guard         (started by `start`) logs wnkit's RSS every minute; kills it above WN_MAX_RSS_KB (200 MB)
#   wnkit.sh check         the Today page, as it opens (Wi-Fi just up): start wnkit if needed, catch up (`sync`, ≤ 45 s),
#                          print "unread N RESULT" (N: DATA/unread; RESULT: OK|FAIL TIME, or timeout), then stop it again
#                          if it wasn't running before and no White Noise screen holds it (HOLD: its pid, while open)
#   wnkit.sh status        the status line (starting | no-account | ready NPUB | busy … | error …)
#   wnkit.sh cmd LINE…     one command line to its FIFO (open/close/send/read/accept; see wnkit.c)
#
# Binary: /opt/cyberslate/bin/wnkit, else DIR/bin/wnkit (tools/build-wn.sh). Data and the account's secret key:
# /var/local/whitenoise-kit (ext4, root only). The screen's files: RUN (RAM). Logs in LOG_DIR: wnkit.txt (wnkit's own:
# never a key) and wnkit-ctl.txt (this script's).

DIR=${WNKIT_DIR:-/opt/cyberslate/whitenoise}
BIN=${WNKIT_BIN:-/opt/cyberslate/bin/wnkit}
[ -x "$BIN" ] || BIN=$DIR/bin/wnkit
DATA=${WNKIT_DATA:-/var/local/whitenoise-kit}
RUN=${WNKIT_RUN:-/tmp/cyberslate/wnkit}
PID=/var/run/wnkit.pid
GUARD=/var/run/wnkit-guard.pid
HOLD=/var/run/wnkit.hold
LOG_DIR=${WNKIT_LOG_DIR:-/mnt/onboard/cyberslate/logs}
LOG=$LOG_DIR/wnkit-ctl.txt
MAX_RSS=${WN_MAX_RSS_KB:-204800}

mkdir -p "$RUN" "$LOG_DIR" 2>/dev/null || true

log() { echo "$(date '+%F %T') wnkit.sh: $*" >> $LOG; }
alive() { p=$(cat $PID 2> /dev/null) && [ -n "$p" ] && [ -d /proc/$p ]; }
stopping() { [ "$(cat $RUN/status 2> /dev/null)" = stopping ]; }

start() {
	if ! alive; then   # (never two on one account: one running without our pid file is adopted, not doubled)
		q=$(pidof wnkit | cut -d' ' -f1)
		[ -n "$q" ] && { echo "$q" > $PID; log "start: wnkit $q was running untracked: adopted"; }
	fi
	if alive && stopping; then   # (closed a moment ago, still sending: let it finish, then a fresh one)
		log "start: the last one is still stopping"
		i=0
		while [ $i -lt 40 ] && alive; do sleep 1; i=$((i + 1)); done
	fi
	if ! alive; then
		log "start"
		rm -f $RUN/status $RUN/net   # (the last run's: not this one's network)
		start-stop-daemon -S -b -m -p $PID -x /bin/sh -- -c "exec $BIN $DATA $RUN >> $LOG_DIR/wnkit.txt 2>&1"
	fi
	start-stop-daemon -K -t -p $GUARD > /dev/null 2>&1 ||
		start-stop-daemon -S -b -m -p $GUARD -x /bin/sh -- "$0" guard
	i=0
	while [ $i -lt 45 ]; do
		s=$(cat $RUN/status 2> /dev/null)
		case "$s" in "" | starting) ;; *) echo "$s"; return 0 ;; esac
		alive || { log "wnkit exited while starting"; echo "error White Noise stopped while starting." ; return 1; }
		sleep 1
		i=$((i + 1))
	done
	log "not ready after 45 s"
	echo "error White Noise didn't start."
	return 1
}

stop() {
	start-stop-daemon -K -p $GUARD > /dev/null 2>&1
	rm -f $GUARD
	if alive; then
		kill "$p"
		i=0
		while [ $i -lt 45 ] && [ -d /proc/$p ]; do sleep 1; i=$((i + 1)); done
		[ -d /proc/$p ] && { log "stop: SIGKILL after 45 s"; kill -9 "$p"; }
	fi
	# only if it still names the one we stopped: a `start` waiting for that one may have written a new one meanwhile
	[ "$(cat $PID 2> /dev/null)" = "$p" ] && rm -f $PID
	log "stop"
}

guard() {   # wnkit's memory: logged every minute; killed above MAX_RSS
	sleep 5
	n=0
	while alive; do
		rss=$(awk '/VmRSS/ {print $2}' /proc/$p/status 2> /dev/null)
		[ $((n % 6)) -eq 0 ] && log "rss ${rss:-?} kB, $(awk '/MemAvailable/ {print $2}' /proc/meminfo) kB available"
		if [ -n "$rss" ] && [ "$rss" -gt "$MAX_RSS" ]; then
			log "rss $rss kB > $MAX_RSS kB: killed"
			kill "$p"
			sleep 5
			kill -9 "$p" 2> /dev/null
			rm -f $PID
			break
		fi
		n=$((n + 1))
		sleep 10
	done
	rm -f $GUARD
}

held() { h=$(cat $HOLD 2> /dev/null) && [ -n "$h" ] && [ -d /proc/$h ]; }

check() {
	was=0
	alive && ! stopping && was=1
	s=$(start) || { echo "unread ? start failed"; return 1; }
	case "$s" in
	ready*) ;;
	*) { [ $was = 1 ] || held; } || stop; echo "unread - $s"; return 0 ;;
	esac
	rm -f $RUN/synced
	echo sync > $RUN/cmd
	i=0
	while [ $i -lt 45 ] && [ ! -s $RUN/synced ]; do sleep 1; i=$((i + 1)); done
	r=$(cat $RUN/synced 2> /dev/null)
	n=$(cat $DATA/unread 2> /dev/null)
	log "check: ${r:-timeout after 45 s}, unread ${n:-?}"
	{ [ $was = 1 ] || held; } || stop
	echo "unread ${n:--} ${r:-timeout}"
}

case "$1" in
start) start ;;
check) check ;;
stop) stop ;;
guard) guard ;;
status) cat $RUN/status 2> /dev/null ;;
cmd)
	shift
	alive || { echo "wnkit isn't running" >&2; exit 1; }
	echo "$*" > $RUN/cmd
	;;
*) echo "usage: wnkit.sh start|stop|check|guard|status|cmd LINE…" >&2; exit 2 ;;
esac
