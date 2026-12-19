#!/bin/sh
# cyberslate/migrations/009-assistant.sh — give pyapps/assistant its Studio-only local grant
# (reads=calendar, local=1) and copy the Radicale CalDAV login so it can maintain its own
# assistant-cal and assistant-todo collections without touching the user's personal calendar/todo.
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
[ -d "$S" ] || { echo "no secrets folder: no assistant grant written"; exit 0; }
mkdir -p "$S/grants" "$S/pyapps/assistant" || exit 1

if [ ! -e "$S/grants/assistant" ]; then
	printf 'keys=voice.env:API_KEY llm.env:API_KEY llm.env:KEY\nhost=api.abvstudio.net\nreads=calendar blankslate\nlocal=1\ntickets=1\n' > "$S/grants/assistant" &&
		chmod 660 "$S/grants/assistant" && echo "grants/assistant written"
else
	echo "grants/assistant is there: left"
fi

if [ -f "$S/pyapps/calendar/caldav.netrc" ] && [ ! -e "$S/pyapps/assistant/caldav.netrc" ]; then
	cp "$S/pyapps/calendar/caldav.netrc" "$S/pyapps/assistant/caldav.netrc.tmp" &&
		chmod 600 "$S/pyapps/assistant/caldav.netrc.tmp" &&
		mv "$S/pyapps/assistant/caldav.netrc.tmp" "$S/pyapps/assistant/caldav.netrc" &&
		echo "pyapps/assistant/caldav.netrc copied from calendar"
fi
exit 0
