#!/bin/sh
# 017-storytime-grant.sh — migrate Storytime from C + storytime-sync.sh to sandboxed pyapps/storytime:
#   1. Grant Storytime its Studio Bearer key (storytime.env / llm.env) for api.abvstudio.net.
#   2. Mark $CYBERSLATE_HOME/storytime as a Python app data folder (.pyapp).
#   3. Carry over any saved minutes= from config/storytime.conf into storytime/settings.conf.
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
H=${CYBERSLATE_HOME:-/mnt/onboard/cyberslate}
mkdir -p "$S/grants"
if [ -e "$S/grants/storytime" ]; then echo "grants/storytime is there: left"
else
	printf 'keys=storytime.env:STORY_KEY llm.env:API_KEY llm.env:KEY\nhost=api.abvstudio.net\n' > "$S/grants/storytime" &&
		chmod 660 "$S/grants/storytime" && echo "grants/storytime written"
fi
mkdir -p "$H/storytime" && : > "$H/storytime/.pyapp"
if [ -f "$H/config/storytime.conf" ] && [ ! -f "$H/storytime/settings.conf" ]; then
	m=$(sed -n 's/^minutes=//p' "$H/config/storytime.conf" | head -1)
	[ -n "$m" ] && printf 'minutes=%s\n' "$m" > "$H/storytime/settings.conf"
fi
