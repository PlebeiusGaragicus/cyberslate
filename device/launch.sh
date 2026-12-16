#!/bin/sh
# launch.sh APP [library] — starts a CyberSlate app on the Kindle Basic 2024: apps = Apps (from the gesture
# watcher), ssh = the SSH app (from its Library scriptlet with `library`, detached), or any app name known to
# `rossini has APP` (e.g. chat, calendar, todo). Runs as root.
# Starts `bin/cyberslate APP` detached so the caller returns at once.
# If an app is already running (even if hidden behind Amazon's UI), it is closed first (saving state on exit)
# before the new one starts.
# From a Library scriptlet, the jailbreak's shell-integration app is in front while we run and Amazon raises the
# Library over our window when it exits. Setting CYBERSLATE_LIBRARY=1 lets the app load immediately and map its
# window once the Library is the active app again (main.c).
# Each launch is logged to /mnt/us/cyberslate/launch.txt with uid and uptime (matching the app log's uptime).
# Also ensures the gesture watcher (`rossini watch`: bottom-edge swipe up opens Apps, and drives the sleep screen)
# is running (it can also be enabled at boot via autostart.sh).
# `apps` opens only where a bottom-edge swipe is unused by Amazon: Home, the Library, or a book's toolbar screen;
# never over a book page (where Amazon uses the swipe). `launch.sh where` prints one of home, toolbar, ours, page;
# the watcher checks on touch-down and launches `apps checked`. Running `apps` while Apps is open closes it.

DIR=${CYBERSLATE_DIR:-/mnt/us/cyberslate}
HOME_DIR=${CYBERSLATE_HOME:-$DIR}
PID=${CYBERSLATE_APP_PID:-/tmp/cyberslate/app.pid}
CHOSEN=${CYBERSLATE_KINDLE_CHOSEN:-/tmp/cyberslate/kindle-chosen}
RECLAIM_LOCK=${CYBERSLATE_RECLAIM_LOCK:-/tmp/cyberslate/reclaim.lock}
mkdir -p -m 1777 /tmp/cyberslate 2>/dev/null || true
mkdir -p "$(dirname "$PID")" 2>/dev/null || true

# where: home (KPPMainApp in front: Home, the Library; or Amazon's UI not running), toolbar (a book's swipe-up screen: Amazon's top
# chrome above the first app window; windows are listed top first), ours (one of our apps is up), or page
# ours: verify the pid file's process is both alive and bin/cyberslate (guards against PID reuse by another program)
ours() {
	[ -f "$PID" ] || return 1
	p=$(cat "$PID" 2>/dev/null)
	[ -n "$p" ] && kill -0 "$p" 2>/dev/null && tr '\0' ' ' < "/proc/$p/cmdline" 2>/dev/null | grep -q 'bin/cyberslate '
}
reclaim_busy() {
	[ -d "$RECLAIM_LOCK" ] || return 1
	rp=$(cat "$RECLAIM_LOCK/pid" 2>/dev/null)
	[ -n "$rp" ] && kill -0 "$rp" 2>/dev/null
}
where() {
	if ours || reclaim_busy; then echo ours; return; fi
	# Amazon's UI is stopped: no Amazon screen can own the swipe
	initctl status lab126_gui 2>/dev/null | grep -q stop/ && { echo home; return; }
	[ "$(lipc-get-prop -s com.lab126.appmgrd activeApp 2>/dev/null)" = com.lab126.KPPMainApp ] && { echo home; return; }
	DISPLAY=:0 xwininfo -root -children 2>/dev/null |
		awk '/IsViewable/ { if (/N:searchBar/) { print "toolbar"; exit } if (/"L:A_/) { print "page"; exit } }' |
		grep . || echo page
}
[ "$1" = where ] && { where; exit 0; }

# any app the program knows (`rossini has APP`: app_apps.c's table)
APP=$1
[ -n "$APP" ] && [ -x "$DIR/bin/cyberslate" ] && "$DIR/bin/cyberslate" has "$APP" || exit 0
if [ "$APP" = apps ] && [ "$2" != checked ] && [ "$(where)" = page ]; then
	echo "$(date '+%F %T') apps: not on a book's page" >> "$DIR/launch.txt"
	exit 0
fi
# Returning from Settings › Kindle in CyberSlate-only mode: reclaim directly without opening a temporary X11 window.
if [ "$APP" = apps ] && [ "${CYBERSLATE_FROM_RECLAIM:-0}" != 1 ]; then
	if reclaim_busy; then
		echo "$(date '+%F %T') apps: reclaim already in progress" >> "$DIR/launch.txt"
		exit 0
	fi
	if [ -f "$CHOSEN" ] && [ -x "$DIR/startup.sh" ] && grep -q '^start=only$' "$HOME_DIR/config/startup.conf" 2>/dev/null; then
		echo "$(date '+%F %T') apps: direct reclaim from Kindle" >> "$DIR/launch.txt"
		mkdir -p "$HOME_DIR/logs" 2>/dev/null || true
		if command -v setsid >/dev/null 2>&1; then
			setsid /bin/sh "$DIR/startup.sh" reclaim < /dev/null >> "$HOME_DIR/logs/startup.txt" 2>&1 &
		else
			/bin/sh "$DIR/startup.sh" reclaim < /dev/null >> "$HOME_DIR/logs/startup.txt" 2>&1 &
		fi
		exit 0
	fi
fi
read -r UP _ < /proc/uptime
echo "$(date '+%F %T') $APP uid=$(id -u)${2:+ ($2)} uptime $UP" >> "$DIR/launch.txt"
[ "$2" = library ] && export CYBERSLATE_LIBRARY=1

WPID=${CYBERSLATE_WATCH_PID:-/tmp/cyberslate/watch.pid}
mkdir -p "$(dirname "$WPID")" 2>/dev/null || true
if [ -x "$DIR/bin/cyberslate" ] && ! { [ -f "$WPID" ] && kill -0 "$(cat "$WPID")" 2>/dev/null; }; then
	setsid "$DIR/bin/cyberslate" watch < /dev/null > /dev/null 2>&1 &
	echo $! > "$WPID"
fi

if ours; then
	old=$(cat "$PID")
	toggle=   # (Apps is open and the gesture came again: just close it, unless Amazon's UI is stopped)
	if [ "$APP" = apps ] && tr '\0' ' ' < "/proc/$old/cmdline" 2>/dev/null | grep -q ' apps'; then
		initctl status lab126_gui 2>/dev/null | grep -q stop/ && exit 0
		toggle=1
	fi
	kill "$old"
	i=0
	while [ $i -lt 40 ] && kill -0 "$old" 2>/dev/null; do
		usleep 100000
		i=$((i + 1))
	done
	# still alive after 4 s: stuck in its loop; SIGKILL so the new launch doesn't open a second window over it
	if kill -0 "$old" 2>/dev/null; then
		echo "$(date '+%F %T') $old still there 4 s after TERM: KILL" >> "$DIR/launch.txt"
		kill -9 "$old"
		i=0
		while [ $i -lt 20 ] && kill -0 "$old" 2>/dev/null; do
			usleep 100000
			i=$((i + 1))
		done
	fi
	[ -n "$toggle" ] && exit 0
fi

[ -x "$DIR/bin/cyberslate" ] || exit 0
rm -f "$PID"
# Pure-Linux mode (Phase 2.3): when cyberslate-powerd is active or X11 is stopped, run directly on /dev/fb0 + /dev/input/event1.
if [ -S "${CYBERSLATE_POWERD_SOCK:-/var/run/cyberslate/powerd.sock}" ] || initctl status x 2>/dev/null | grep -q stop/; then
	export CYBERSLATE_EVDEV=1 CYBERSLATE_NOWINDOW=1
fi
start-stop-daemon -S -b -m -p "$PID" -x "$DIR/bin/cyberslate" -- "$APP"
