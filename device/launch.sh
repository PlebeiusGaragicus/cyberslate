#!/bin/sh
# launch.sh APP [library] — starts one of our apps on the Kindle Basic 2024: apps = Apps (from the gesture
# watcher; the Today page until 2026-11-07, now the sleep screen), ssh = the SSH app (its Library item,
# `library`, detached); chat, calendar, todo (Calendar
# on its To-do tab) directly. (Until 2026-10-30 also Amazon's search bar, ;bot ;cal via cmds.sh, and Library
# items for Chat and Calendar.) Runs as root.
# Starts `bin/rossini APP` detached, so the caller returns at once.
# If one of ours is up already (it can be hidden behind Amazon's UI), it is closed first (it
# saves on the way out) and the new one started.
# From a Library item, the jailbreak's shell-integration "app" is in front while we run, and when
# it quits Amazon brings the Library back to the front — over our window (2026-10-29). The app
# starts at once with ROSSINI_LIBRARY=1: it loads meanwhile and shows its window once the Library
# is the active app again (main.c; until 2026-10-30 this script waited first, then started it).
# Each launch is logged to /mnt/us/rossini/launch.txt with the user it runs as and the uptime (to line
# up with the app's log, which has the uptime at its start).
# It also starts the gesture watcher (`rossini watch`: a swipe up from the bottom edge opens Apps; it also
# runs the sleep screen) if it isn't running (it also starts at boot: autostart.sh).
# `apps` opens only where that swipe means nothing to Amazon (the user, 2026-10-30): Home or the
# Library, or a book's swipe-up screen; never over a book's page (there the swipe brings Amazon's
# screen; a two-finger hold, the gesture before, also looked up a word and its card covered our ✕).
# `launch.sh where` prints which it is (home, toolbar, ours, page); the watcher asks it as the finger
# lands and then runs `apps checked`. `apps` while Apps is open closes it.

DIR=/mnt/us/rossini
PID=/tmp/rossini-app.pid

# where: home (KPPMainApp in front: Home, the Library; or Amazon's UI not running), toolbar (a book's swipe-up screen: Amazon's top
# chrome above the first app window; windows are listed top first), ours (one of our apps is up), or page
# ours: the pid file's process is alive AND is rossini (2026-11-12: a pid used again by another program said "ours"
# for good, so the swipe did nothing, and the kill below went to that program)
ours() {
	[ -f $PID ] || return 1
	p=$(cat $PID 2>/dev/null)
	[ -n "$p" ] && kill -0 "$p" 2>/dev/null && tr '\0' ' ' < "/proc/$p/cmdline" 2>/dev/null | grep -q 'bin/rossini '
}
where() {
	if ours; then echo ours; return; fi
	# (Amazon's UI down: nothing of Amazon's for the swipe to mean; 2026-11-28, the our-side-only plan's tests)
	initctl status lab126_gui 2>/dev/null | grep -q stop/ && { echo home; return; }
	[ "$(lipc-get-prop -s com.lab126.appmgrd activeApp 2>/dev/null)" = com.lab126.KPPMainApp ] && { echo home; return; }
	DISPLAY=:0 xwininfo -root -children 2>/dev/null |
		awk '/IsViewable/ { if (/N:searchBar/) { print "toolbar"; exit } if (/"L:A_/) { print "page"; exit } }' |
		grep . || echo page
}
[ "$1" = where ] && { where; exit 0; }

# any app the program knows (`rossini has APP`: app_apps.c's table; until 2026-11-12 a list of six here)
APP=$1
[ -n "$APP" ] && [ -x $DIR/bin/rossini ] && $DIR/bin/rossini has "$APP" || exit 0
if [ "$APP" = apps ] && [ "$2" != checked ] && [ "$(where)" = page ]; then
	echo "$(date '+%F %T') apps: not on a book's page" >> $DIR/launch.txt
	exit 0
fi
read -r UP _ < /proc/uptime
echo "$(date '+%F %T') $APP uid=$(id -u)${2:+ ($2)} uptime $UP" >> $DIR/launch.txt
[ "$2" = library ] && export ROSSINI_LIBRARY=1

WPID=/tmp/rossini-watch.pid
if [ -x $DIR/bin/rossini ] && ! { [ -f $WPID ] && kill -0 "$(cat $WPID)" 2>/dev/null; }; then
	setsid $DIR/bin/rossini watch < /dev/null > /dev/null 2>&1 &
	echo $! > $WPID
fi

if ours; then
	old=$(cat $PID)
	toggle=   # (Apps is open and the gesture came again: just close it)
	[ "$APP" = apps ] && tr '\0' ' ' < /proc/$old/cmdline 2>/dev/null | grep -q ' apps' && toggle=1
	kill "$old"
	i=0
	while [ $i -lt 40 ] && kill -0 "$old" 2>/dev/null; do
		usleep 100000
		i=$((i + 1))
	done
	# still there after 4 s: it is stuck (its loop never saw the signal). Killed, so the new one isn't a second window
	# over it (2026-11-12: until then the pid file was removed and the old app left running)
	if kill -0 "$old" 2>/dev/null; then
		echo "$(date '+%F %T') $old still there 4 s after TERM: KILL" >> $DIR/launch.txt
		kill -9 "$old"
		i=0
		while [ $i -lt 20 ] && kill -0 "$old" 2>/dev/null; do
			usleep 100000
			i=$((i + 1))
		done
	fi
	[ -n "$toggle" ] && exit 0
fi

[ -x $DIR/bin/rossini ] || exit 0
rm -f $PID
start-stop-daemon -S -b -m -p $PID -x $DIR/bin/rossini -- "$APP"
