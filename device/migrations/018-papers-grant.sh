#!/bin/sh
# 018-papers-grant.sh — migrate Papers (arXiv + Files OCR tab) from C to sandboxed pyapps/papers:
#   1. Grant Papers its Studio Bearer key for api.abvstudio.net (for Files / GLM-OCR).
#   2. Mark $CYBERSLATE_HOME/papers as a Python app data folder (.pyapp).
#   3. Carry over existing config/papers-topics.txt, cache/papers/*, and ocr/* into $CYBERSLATE_HOME/papers/.
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
H=${CYBERSLATE_HOME:-/mnt/onboard/cyberslate}
mkdir -p "$S/grants"
if [ -e "$S/grants/papers" ]; then echo "grants/papers is there: left"
else
	printf 'keys=photos.env:PHOTOS_KEY storytime.env:STORY_KEY llm.env:API_KEY llm.env:KEY voice.env:API_KEY\nhost=api.abvstudio.net\n' > "$S/grants/papers" &&
		chmod 660 "$S/grants/papers" && echo "grants/papers written"
fi
mkdir -p "$H/papers/cache" "$H/papers/ocr" && : > "$H/papers/.pyapp"
if [ -f "$H/config/papers-topics.txt" ] && [ ! -f "$H/papers/topics.txt" ]; then
	cp -p "$H/config/papers-topics.txt" "$H/papers/topics.txt"
fi
if [ -d "$H/cache/papers" ]; then
	for f in "$H/cache/papers"/*; do
		[ -f "$f" ] || continue
		bn=${f##*/}
		[ -e "$H/papers/cache/$bn" ] || cp -p "$f" "$H/papers/cache/$bn"
	done
fi
if [ -d "$H/ocr" ] && [ ! -f "$H/papers/ocr/docs.json" ]; then
	cp -pR "$H/ocr"/* "$H/papers/ocr/" 2>/dev/null || true
fi
