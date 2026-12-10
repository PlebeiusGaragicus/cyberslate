#!/bin/sh
# rossini/migrations/006-studio-grant.sh — Settings › Studio (pyapps/studio, 2026-12-10) asks the Studio how it is
# (GET /system/overview: its queue, load, memory, heat) with the Studio's key: the app gets the grant of that key for
# that host if it has none yet (rossini sends the key; the app never has it), readable by the group as the other
# grants are. Run once on the Kindle by the deploy's swap. (The host is ABVStudio's until its rename to Cyberstudio:
# then every grant's host line changes, by a migration of its own.)
S=${ROSSINI_SECRETS:-/var/local/rossini}
[ -d "$S" ] || { echo "no secrets folder: no grant written"; exit 0; }
mkdir -p "$S/grants" || exit 1
if [ -e "$S/grants/studio" ]; then echo "grants/studio is there: left"; exit 0; fi
printf 'keys=llm.env:API_KEY llm.env:KEY voice.env:API_KEY\nhost=api.abvstudio.net\n' > "$S/grants/studio" &&
	chmod 660 "$S/grants/studio" && echo "grants/studio written"
