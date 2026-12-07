#!/bin/sh
# autostart.sh on|off|status — the gesture watcher at boot on the Kindle Basic 2024 (the user, 2026-10-30).
#
#   on      writes /etc/upstart/rossini-watch.conf (a new file: nothing of Amazon's is changed) and starts it
#   off     stops it and removes that file; the watcher then starts with the first launch of one of our
#           apps again (launch.sh), as before
#   status  whether the job is installed and running
#
# The job starts once Amazon's UI is up (as Amazon's own apps and the Oasis's Block Clock do), waits for
# the storage, writes /tmp/rossini-watch.pid (launch.sh's check) and runs `rossini watch`. Respawned if
# it dies (at most 5 times in 5 minutes). It never takes over the screen; the Kindle boots normally even
# if something is wrong with it. / is read-only here: remounted rw only to write or remove the file.
# A full copy of the root filesystem from before (firmware/rossini-5.19.6/ on the Mac) is the backup.
# After deploying a new bin/rossini: `restart rossini-watch` (or off + on).
# Log: /mnt/us/rossini/logs/autostart.txt.

JOB=/etc/upstart/rossini-watch.conf
WPID=/tmp/rossini-watch.pid
LOG=/mnt/us/rossini/logs/autostart.txt
note() { echo "$1"; echo "$(date '+%F %T') $1" >> "$LOG"; }
rootfs_rw() { mntroot rw; }
rootfs_ro() { sync; mntroot ro; }

case "$1" in
on)
	rootfs_rw || { note "couldn't remount / read-write"; exit 1; }
	trap rootfs_ro EXIT
	cat > "$JOB" <<-'EOF'
	# The Kindle Basic 2024's gesture watcher: two fingers held still 1 s open our apps.
	# Installed by /mnt/us/rossini/autostart.sh on; `autostart.sh off` removes this file.
	description "rossini watch: the two-finger hold that opens our apps"
	start on started lab126_gui
	stop on stopping lab126_gui
	respawn
	respawn limit 5 300
	normal exit 0
	script
		export PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin
		# the storage (/mnt/us, a FUSE layer) may still be mounting: wait up to 60 s
		i=0
		while [ ! -x /mnt/us/rossini/bin/rossini ] && [ $i -lt 60 ]; do sleep 1; i=$((i + 1)); done
		[ -x /mnt/us/rossini/bin/rossini ] || exit 0
		echo $$ > /tmp/rossini-watch.pid
		exec /mnt/us/rossini/bin/rossini watch
	end script
	EOF
	rootfs_ro
	trap - EXIT
	initctl reload-configuration 2>/dev/null
	# hand over from a watcher launch.sh started (two would open the strip twice)
	[ -f $WPID ] && kill "$(cat $WPID)" 2>/dev/null
	sleep 1
	start rossini-watch
	note "on: $JOB installed, $(status rossini-watch 2>&1)"
	;;
off)
	stop rossini-watch 2>/dev/null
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
	status rossini-watch 2>&1
	;;
*)
	echo "usage: autostart.sh on|off|status"
	exit 2
	;;
esac
