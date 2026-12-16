#!/bin/sh
# autostart.sh on|off|status — manages the gesture watcher at boot on the Kindle Basic 2024.
#
#   on      writes /etc/upstart/cyberslate-watch.conf (a new file: nothing of Amazon's is changed) and starts it
#   off     stops it and removes that file; the watcher then starts on the first launch of one of our
#           apps (launch.sh)
#   status  whether the job is installed and running
#
# The job starts once Amazon's UI is up (as Amazon's own apps do), waits for the storage, writes
# /tmp/cyberslate/watch.pid (launch.sh's check), and runs `cyberslate watch`. Respawned if it dies (at most
# 5 times in 5 minutes). It never takes over the screen; the Kindle boots normally even if something is
# wrong with it. / is read-only here: remounted rw only to write or remove the file.
# After deploying a new bin/cyberslate: `restart cyberslate-watch` (or off + on).
# Log: /mnt/us/cyberslate/logs/autostart.txt.

JOB=/etc/upstart/cyberslate-watch.conf
WPID=/tmp/cyberslate/watch.pid
LOG=/mnt/us/cyberslate/logs/autostart.txt
note() { echo "$1"; echo "$(date '+%F %T') $1" >> "$LOG"; }
rootfs_rw() { mntroot rw; }
rootfs_ro() { sync; mntroot ro; }

case "$1" in
on)
	rootfs_rw || { note "couldn't remount / read-write"; exit 1; }
	trap rootfs_ro EXIT
	cat > "$JOB" <<-'EOF'
	# The Kindle Basic 2024's gesture watcher: two fingers held still 1 s open our apps.
	# Installed by /mnt/us/cyberslate/autostart.sh on; `autostart.sh off` removes this file.
	description "cyberslate watch: bottom-edge swipe opens our apps"
	start on started lab126_gui
	stop on stopping lab126_gui
	respawn
	respawn limit 5 300
	normal exit 0
	script
		export PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin
		[ -f /tmp/cyberslate/boot-fallback ] || [ -f /mnt/us/cyberslate/KINDLE ] || [ -f /mnt/us/KINDLE ] && exit 0
		# the storage (/mnt/us, a FUSE layer) may still be mounting: wait up to 60 s
		i=0
		while [ ! -x /mnt/us/cyberslate/bin/cyberslate ] && [ $i -lt 60 ]; do sleep 1; i=$((i + 1)); done
		[ -x /mnt/us/cyberslate/bin/cyberslate ] || exit 0
		mkdir -p -m 1777 /tmp/cyberslate 2>/dev/null || true
		echo $$ > /tmp/cyberslate/watch.pid
		exec /mnt/us/cyberslate/bin/cyberslate watch
	end script
	EOF
	rootfs_ro
	trap - EXIT
	initctl reload-configuration 2>/dev/null
	# hand over from a watcher launch.sh started (two would open the strip twice)
	[ -f $WPID ] && kill "$(cat $WPID)" 2>/dev/null
	sleep 1
	start cyberslate-watch
	note "on: $JOB installed, $(status cyberslate-watch 2>&1)"
	;;
off)
	stop cyberslate-watch 2>/dev/null
	rootfs_rw || { note "couldn't remount / read-write"; exit 1; }
	trap rootfs_ro EXIT
	rm -f "$JOB"
	rootfs_ro
	trap - EXIT
	initctl reload-configuration 2>/dev/null
	rm -f $WPID
	note "off: $JOB removed"
	;;
status)
	[ -f "$JOB" ] && echo "installed: $JOB" || echo "not installed"
	status cyberslate-watch 2>&1
	;;
*)
	echo "usage: autostart.sh on|off|status"
	exit 2
	;;
esac
