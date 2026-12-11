#!/bin/sh
# rossini/migrations/008-academy.sh — the Academy's id is "academy"; a Kindle that had it as "plato" has its lessons,
# its key grant and its Hidden apps line under that name: each is moved to the new one. Run once on the Kindle by the
# deploy's swap, our app closed. It moves and never overwrites: a thing whose new place is taken stays where it was,
# and is named. The old program folder (pyapps/plato, which a deploy never deletes) is removed once the new one is
# there, or Apps would show two Academies.
H=/mnt/us/rossini
S=${ROSSINI_SECRETS:-/var/local/rossini}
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
