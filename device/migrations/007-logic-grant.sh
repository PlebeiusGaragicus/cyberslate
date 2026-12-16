#!/bin/sh
# cyberslate/migrations/007-logic-grant.sh — Logic (pyapps/logic/) reads its lessons aloud in a Studio voice
# (py/voiceover.py), as Math does: give it the grant of ABVStudio's key for api.abvstudio.net if it has none yet
# (rossini sends the key; the app never sees it), readable by the group like the other voice grants.
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
[ -d "$S" ] || { echo "no secrets folder: no grant written"; exit 0; }
mkdir -p "$S/grants" || exit 1
if [ -e "$S/grants/logic" ]; then echo "grants/logic is there: left"; exit 0; fi
printf 'keys=voice.env:API_KEY llm.env:API_KEY llm.env:KEY\nhost=api.abvstudio.net\n' > "$S/grants/logic" &&
	chmod 660 "$S/grants/logic" && echo "grants/logic written"
