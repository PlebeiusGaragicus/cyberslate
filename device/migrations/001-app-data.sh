#!/bin/sh
# cyberslate/migrations/001-app-data.sh — moves each Python app's files into its sandboxed data folder,
# /mnt/us/cyberslate/ID/ (each app process sees only that folder of /mnt/us: pyapp.c, toolkit/jail.h). Run once on the
# Kindle by the deploy's swap (tools/deploy.sh), our app closed. It moves and never deletes or overwrites: a
# file whose new place is taken stays where it was, and is named.
H=/mnt/us/cyberslate
mv1() {   # mv1 FROM TO: FROM moved to TO, if FROM is there and TO isn't
	[ -e "$1" ] || return 0
	if [ -e "$2" ]; then echo "left: $1 (its new place, $2, is taken)"; return 0; fi
	mkdir -p "$(dirname "$2")" && mv "$1" "$2" && echo "moved: $1 -> $2"
}
all() {   # all DIR TO: everything in DIR (dot files too) into TO, then DIR itself if it's empty
	[ -d "$1" ] || return 0
	for f in "$1"/* "$1"/.[!.]*; do [ -e "$f" ] && mv1 "$f" "$2/${f##*/}"; done
	rmdir "$1" 2>/dev/null && echo "removed (empty): $1"
	return 0
}
# the mark of an app's data folder (pyapp.c's pa_data_ok): the six apps' folders are theirs
for a in blockclock eyeball journal photos quizme todo; do mkdir -p "$H/$a" && : > "$H/$a/.pyapp"; done
all /mnt/us/journal "$H/journal"                       # journal.jsonl, images/
all /mnt/us/todo "$H/todo"                             # todo.jsonl, done.jsonl, caldav/
mv1 "$H/config/caldav.conf" "$H/todo/caldav.conf"      # the To-do's sync: its server's address (the login: /var/local/cyberslate)
mv1 "$H/config/blockclock.conf" "$H/blockclock/blockclock.conf"
mv1 "$H/cache/blockclock" "$H/blockclock/cache"        # Bitcoin's last numbers and prices
mv1 "$H/eyeball.best" "$H/eyeball/best"
mv1 "$H/config/sleep-photo.id" "$H/photos/sleep-photo.id"   # (config/sleep-photo.jpg stays: the sleep screen's, the system's)
mv1 "$H/config/quizme.conf" "$H/quizme/quizme.conf"
exit 0
