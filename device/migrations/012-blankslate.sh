#!/bin/sh
# cyberslate/migrations/012-blankslate.sh — give Blank Slate (pyapps/blankslate) its grant: books=1, so a chat about a
# book, a paper, an article or a recording is told what the slate tells of it (app.about) and a book's tools run for
# it. It holds no key and reads no other app's data. Readable by the group like the other grants.
S=${CYBERSLATE_SECRETS:-/var/local/cyberslate}
[ -d "$S" ] || { echo "no secrets folder: no grant written"; exit 0; }
mkdir -p "$S/grants" || exit 1
if [ -e "$S/grants/blankslate" ]; then echo "grants/blankslate is there: left"; exit 0; fi
printf 'books=1\n' > "$S/grants/blankslate" && chmod 660 "$S/grants/blankslate" && echo "grants/blankslate written"
