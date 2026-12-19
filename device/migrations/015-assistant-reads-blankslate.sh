#!/bin/sh
# cyberslate/migrations/015-assistant-reads-blankslate.sh — grant pyapps/assistant
# read-only access to Blank Slate chats (reads=… blankslate in grants/assistant).
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
G="$S/grants/assistant"
[ -f "$G" ] || { echo "grants/assistant missing: skipped"; exit 0; }
if grep -qE '^reads=.*\bblankslate\b' "$G"; then
	echo "grants/assistant already grants reads blankslate"
	exit 0
fi
if grep -q '^reads=' "$G"; then
	awk '/^reads=/{print $0 " blankslate"; next}{print}' "$G" > "$G.tmp" &&
		chmod 660 "$G.tmp" && mv "$G.tmp" "$G" &&
		echo "grants/assistant: added blankslate to reads="
else
	printf 'reads=calendar blankslate\n' >> "$G" && chmod 660 "$G" &&
		echo "grants/assistant: added reads=calendar blankslate"
fi
exit 0
