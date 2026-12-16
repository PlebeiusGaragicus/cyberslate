#!/bin/sh
# cyberslate/migrations/006-studio-grant.sh — writes the ABVStudio key grant for Settings › Studio (pyapps/studio) so it
# can query GET /system/overview (queue, load, memory, temperature) without seeing the key directly; group-readable
# like the other grants. Run once on the Kindle by the deploy's swap.
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
[ -d "$S" ] || { echo "no secrets folder: no grant written"; exit 0; }
mkdir -p "$S/grants" || exit 1
if [ -e "$S/grants/studio" ]; then echo "grants/studio is there: left"; exit 0; fi
printf 'keys=llm.env:API_KEY llm.env:KEY voice.env:API_KEY\nhost=api.abvstudio.net\n' > "$S/grants/studio" &&
	chmod 660 "$S/grants/studio" && echo "grants/studio written"
