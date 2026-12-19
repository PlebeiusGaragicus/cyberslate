#!/bin/sh
# cyberslate/migrations/014-ocr-grant.sh — writes the ABVStudio key grant for Experiments › OCR (pyapps/ocr) so it
# can upload scans/PDFs, sync OCR documents, fetch Markdown and e-ink pages without seeing the key directly.
# Run once on the Kindle by the deploy's swap.
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
[ -d "$S" ] || { echo "no secrets folder: no grant written"; exit 0; }
mkdir -p "$S/grants" || exit 1
if [ -e "$S/grants/ocr" ]; then echo "grants/ocr is there: left"; exit 0; fi
printf 'keys=photos.env:PHOTOS_KEY storytime.env:STORY_KEY llm.env:API_KEY llm.env:KEY voice.env:API_KEY\nhost=api.abvstudio.net\n' > "$S/grants/ocr" &&
	chmod 660 "$S/grants/ocr" && echo "grants/ocr written"
