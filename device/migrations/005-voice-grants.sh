#!/bin/sh
# cyberslate/migrations/005-voice-grants.sh — writes ABVStudio key grants for the Academy and Debate so they can play
# Studio voices (py/voiceover.py: Academy's lessons, Debate's Spectrum game) without seeing the key directly;
# group-readable like the other voice grants. Run once on the Kindle by the deploy's swap (devices with an older
# grants/plato are migrated by 008-academy.sh).
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
[ -d "$S" ] || { echo "no secrets folder: no grant written"; exit 0; }
mkdir -p "$S/grants" || exit 1
for id in academy debate; do
	if [ -e "$S/grants/$id" ]; then echo "grants/$id is there: left"; continue; fi
	printf 'keys=voice.env:API_KEY llm.env:API_KEY llm.env:KEY\nhost=api.abvstudio.net\n' > "$S/grants/$id" &&
		chmod 660 "$S/grants/$id" && echo "grants/$id written"
done
