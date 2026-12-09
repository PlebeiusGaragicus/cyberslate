#!/bin/sh
# rossini/migrations/005-voice-grants.sh — the Academy (plato) and the Agora (debate) say their words in the Studio's
# voices (py/voiceover.py, 2026-12-08: Plato's lessons; the Agora's Spectrum game): each gets the grant of ABVStudio's
# key for that host, if it has none yet (rossini sends the key; the app never has it). Run once on the Kindle by the
# deploy's swap. (Plato's was written by hand on the Basic on 2026-12-08; it is left as it is.)
S=${ROSSINI_SECRETS:-/var/local/rossini}
[ -d "$S" ] || { echo "no secrets folder: no grant written"; exit 0; }
mkdir -p "$S/grants" || exit 1
for id in plato debate; do
	if [ -e "$S/grants/$id" ]; then echo "grants/$id is there: left"; continue; fi
	printf 'keys=voice.env:API_KEY llm.env:API_KEY llm.env:KEY\nhost=api.abvstudio.net\n' > "$S/grants/$id" &&
		chmod 600 "$S/grants/$id" && echo "grants/$id written"
done
