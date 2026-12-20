#!/bin/sh
# cyberslate/migrations/016-photos-grant.sh — writes the ABVStudio key grant for Images (pyapps/photos) so it
# can browse canvases, fetch photos, and run Studio generations without seeing the key directly.
# Run once on the Kobo by the deploy's swap.
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
[ -d "$S" ] || { echo "no secrets folder: no grant written"; exit 0; }
mkdir -p "$S/grants" || exit 1
if [ -e "$S/grants/photos" ]; then echo "grants/photos is there: left"; exit 0; fi
printf 'keys=photos.env:PHOTOS_KEY storytime.env:STORY_KEY llm.env:API_KEY llm.env:KEY voice.env:API_KEY\nhost=api.abvstudio.net\n' > "$S/grants/photos" &&
	chmod 660 "$S/grants/photos" && echo "grants/photos written"
