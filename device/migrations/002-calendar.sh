#!/bin/sh
# cyberslate/migrations/002-calendar.sh — migrates data from the standalone C Calendar and To-do apps into the unified
# Python Calendar app (pyapps/calendar, which owns Calendar, To-do, and Today): moves app data into
# /mnt/us/cyberslate/calendar/ and secrets into rossini's per-app secrets store. Run once on the Kindle by the deploy's
# swap, our app closed. It moves and never overwrites; obsolete files go to /mnt/us/cyberslate/backup/.
#   todo/{todo.jsonl,done.jsonl,caldav/,caldav.conf,sync.json,…}        → calendar/
#   /var/local/cyberslate/pyapps/todo/ (the To-do's login)                   → …/pyapps/calendar/
#   /var/local/cyberslate/calendars.txt ("NAME URL" lines)                   → calendar/calendars.json (names; hidden ones
#       from config/calendars-hidden.txt) and …/pyapps/calendar/cal-cN.url (each address: root's, 0600)
#   cache/agenda/N-NAME.ics, synced                                       → calendar/feeds/cN.ics, synced
#   agenda.view; cache/added-events.jsonl; cache/basil-events.txt         → calendar/view; calendar/…
#   add-event.env's CALENDAR                                              → calendar/add-event.json
#   the grant of the Google script's token (grants/calendar), if add-event.env is there and no grant is
H=${CYBERSLATE_HOME:-/mnt/us/cyberslate} S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
C=$H/calendar B=$H/backup/before-python-calendar
mv1() {   # mv1 FROM TO: FROM moved to TO, if FROM is there and TO isn't
	[ -e "$1" ] || return 0
	if [ -e "$2" ]; then echo "left: $1 (its new place, $2, is taken)"; return 0; fi
	mkdir -p "$(dirname "$2")" && mv "$1" "$2" && echo "moved: $1 -> $2"
}
if [ -e "$C" ] && [ ! -e "$C/.pyapp" ]; then echo "$C is there and isn't an app's data folder: nothing moved"; exit 1; fi
mkdir -p "$C/feeds" && : > "$C/.pyapp"

# the To-do's files (its feed for the C screens and its scratch folder aren't needed any more)
for f in "$H"/todo/* "$H"/todo/.[!.]*; do
	[ -e "$f" ] || continue
	case ${f##*/} in .pyapp | feed.json | .jobs) mv1 "$f" "$B/todo/${f##*/}" ;; *) mv1 "$f" "$C/${f##*/}" ;; esac
done
rmdir "$H/todo" 2>/dev/null && echo "removed (empty): $H/todo"
mkdir -p "$S/pyapps/calendar" && chmod 700 "$S/pyapps" "$S/pyapps/calendar"
for f in "$S"/pyapps/todo/*; do [ -e "$f" ] && mv1 "$f" "$S/pyapps/calendar/${f##*/}"; done
rmdir "$S/pyapps/todo" 2>/dev/null

# the calendars: each line's name into calendars.json, its address to rossini's keeping, its feed as fetched
if [ -f "$S/calendars.txt" ] && [ ! -e "$C/calendars.json" ]; then
	k=0 json=
	while IFS= read -r line || [ -n "$line" ]; do
		line=$(printf '%s' "$line" | tr -d '\r' | sed 's/^[ 	]*//')
		case $line in '' | '#'*) continue ;; esac
		name=${line%%[ 	]*} url=$(printf '%s' "$line" | sed 's/^[^ 	]*[ 	]*//;s/[ 	].*$//')
		case $name in http*) [ "$url" = "$line" ] || [ -z "$url" ] && url=$name name="Calendar $((k + 1))" ;; esac
		case $url in http://* | https://*) ;; *) echo "skipped (no address): $name"; continue ;; esac
		[ $k -ge 8 ] && break
		safe=$(printf '%s' "$name" | sed 's/[^A-Za-z0-9_-]/_/g')
		id=c$((k + 1))
		printf '%s\n' "$url" > "$S/pyapps/calendar/cal-$id.url" && chmod 600 "$S/pyapps/calendar/cal-$id.url"
		mv1 "$H/cache/agenda/$k-$safe.ics" "$C/feeds/$id.ics"
		hid=
		grep -qxF "$name" "$H/config/calendars-hidden.txt" 2>/dev/null && hid=', "hidden": 1'
		q=$(printf '%s' "$name" | sed 's/\\/\\\\/g;s/"/\\"/g')
		json="$json${json:+, }{\"id\": \"$id\", \"name\": \"$q\"$hid}"
		echo "calendar $id: $name$hid"
		k=$((k + 1))
	done < "$S/calendars.txt"
	printf '[%s]\n' "$json" > "$C/calendars.json"
	mv1 "$S/calendars.txt" "$S/calendars.txt.before-python-calendar"
	mv1 "$H/config/calendars-hidden.txt" "$B/calendars-hidden.txt"
fi
mv1 "$H/cache/agenda/synced" "$C/feeds/synced"
[ -d "$H/cache/agenda" ] && mv1 "$H/cache/agenda" "$B/cache-agenda"
mv1 "$H/agenda.view" "$C/view"
mv1 "$H/cache/added-events.jsonl" "$C/added-events.jsonl"
mv1 "$H/cache/basil-events.txt" "$C/basil-events.txt"
if [ -f "$S/add-event.env" ]; then
	cal=$(sed -n 's/^CALENDAR=//p' "$S/add-event.env" | tr -d '\r"' | head -n 1)
	q=$(printf '%s' "$cal" | sed 's/\\/\\\\/g;s/"/\\"/g')
	[ -n "$cal" ] && [ ! -e "$C/add-event.json" ] && printf '{"calendar": "%s"}\n' "$q" > "$C/add-event.json"
	if [ ! -e "$S/grants/calendar" ]; then
		mkdir -p "$S/grants" && printf 'keys=add-event.env:TOKEN\nhost=script.google.com\n' > "$S/grants/calendar" && chmod 600 "$S/grants/calendar" &&
			echo "granted: add-event.env's TOKEN to calendar, for script.google.com"
	fi
fi
# the To-do's own app: its code and what rossini kept of it
for f in todo todo.good todo.caps todo.bad todo.face; do mv1 "$H/pyapps/$f" "$B/pyapps/$f"; done
exit 0
