#!/bin/sh
# cyberslate/migrations/004-talk.sh — writes Talk's grant of ABVStudio's key for listing callable voices
# (GET api.abvstudio.net/v1/calls; rossini sends the key, the app never has it), if there is none yet. The call's own
# sound is cyberslate-duplex's, which reads the key itself. Run once on the Kindle by the deploy's swap.
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
[ -d "$S" ] || { echo "no secrets folder: no grant written"; exit 0; }
if [ -e "$S/grants/talk" ]; then echo "grants/talk is there: left"; exit 0; fi
mkdir -p "$S/grants" && printf 'keys=voice.env:API_KEY llm.env:API_KEY llm.env:KEY\nhost=api.abvstudio.net\n' > "$S/grants/talk" &&
	chmod 600 "$S/grants/talk" && echo "grants/talk written"
