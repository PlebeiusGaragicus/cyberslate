#!/bin/sh
# cyberslate/migrations/010-assistant-tickets.sh — grant pyapps/assistant read + create access
# to system tickets (tickets=1 in grants/assistant; never edit or delete).
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
G="$S/grants/assistant"
[ -f "$G" ] || { echo "grants/assistant missing: skipped"; exit 0; }
if grep -q '^tickets=1$' "$G"; then
	echo "grants/assistant already has tickets=1"
else
	printf 'tickets=1\n' >> "$G" && chmod 660 "$G" && echo "grants/assistant: added tickets=1"
fi
exit 0
