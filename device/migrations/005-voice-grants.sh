#!/bin/sh
# rossini/migrations/005-voice-grants.sh — the Academy (plato) and the Agora (debate) say their words in the Studio's
# voices (py/voiceover.py, 2026-12-08: Plato's lessons; the Agora's Spectrum game): each gets the grant of ABVStudio's
# key for that host if it has none yet (rossini sends the key; the app never has it), readable by the group as the
# other grants are. Run once on the Kindle by the deploy's swap. (On the Basic, Plato's was written by hand on
# 2026-12-08 and debate's by this script, run by hand: both left as they are.)
S=${ROSSINI_SECRETS:-/var/local/rossini}
[ -d "$S" ] || { echo "no secrets folder: no grant written"; exit 0; }
mkdir -p "$S/grants" || exit 1
for id in plato debate; do
	if [ -e "$S/grants/$id" ]; then echo "grants/$id is there: left"; continue; fi
	printf 'keys=voice.env:API_KEY llm.env:API_KEY llm.env:KEY\nhost=api.abvstudio.net\n' > "$S/grants/$id" &&
		chmod 660 "$S/grants/$id" && echo "grants/$id written"
done
