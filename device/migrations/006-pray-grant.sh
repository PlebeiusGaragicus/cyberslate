#!/bin/sh
# cyberslate/migrations/006-pray-grant.sh — Pray (pyapps/pray/) speaks each contemplative guide in a Studio
# voice (py/voiceover.py): give it the grant of ABVStudio's key for api.abvstudio.net if it has none yet
# (rossini sends the key; the app never sees it), readable by the group like the other voice grants.
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
[ -d "$S" ] || { echo "no secrets folder: no grant written"; exit 0; }
mkdir -p "$S/grants" || exit 1
if [ -e "$S/grants/pray" ]; then echo "grants/pray is there: left"; exit 0; fi
printf 'keys=voice.env:API_KEY llm.env:API_KEY llm.env:KEY\nhost=api.abvstudio.net\n' > "$S/grants/pray" &&
	chmod 660 "$S/grants/pray" && echo "grants/pray written"
