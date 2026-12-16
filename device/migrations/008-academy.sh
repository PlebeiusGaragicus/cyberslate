#!/bin/sh
# cyberslate/migrations/008-academy.sh — migrates devices with legacy "plato" paths to the Academy's "academy" id:
# moves its data folder, key grant, and hidden.conf entry, and removes pyapps/plato once pyapps/academy is installed
# (a deploy never deletes pyapps folders, so leaving it would show two Academies in Apps). Run once on the Kindle
# by the deploy's swap, our app closed. Moves and never overwrites; existing targets are left untouched and logged.
H=/mnt/us/cyberslate
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
mv1() {   # mv1 FROM TO: FROM moved to TO, if FROM is there and TO isn't
	[ -e "$1" ] || return 0
	if [ -e "$2" ]; then echo "left: $1 (its new place, $2, is taken)"; return 0; fi
	mv "$1" "$2" && echo "moved: $1 -> $2"
}
mv1 "$H/plato" "$H/academy"   # its data: lessons, the learner's model, questions kept for later
mv1 "$S/grants/plato" "$S/grants/academy"   # the Studio's key for its voices and lessons
if grep -q '^plato=' "$H/config/hidden.conf" 2>/dev/null && ! grep -q '^academy=' "$H/config/hidden.conf"; then
	sed 's/^plato=/academy=/' "$H/config/hidden.conf" > "$H/config/hidden.conf.new" &&
		mv "$H/config/hidden.conf.new" "$H/config/hidden.conf" && echo "hidden.conf: plato -> academy"
fi
if [ -f "$H/pyapps/academy/main.py" ] && [ -d "$H/pyapps/plato" ]; then
	rm -rf "$H/pyapps/plato" && echo "removed: $H/pyapps/plato (the program is pyapps/academy now)"
fi
exit 0
