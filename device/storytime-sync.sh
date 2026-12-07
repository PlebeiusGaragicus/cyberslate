#!/bin/sh
# storytime-sync.sh — Storytime's one sync with ABVStudio (2026-11-06; docs/proposal-storytime.md, "The API"), run by the
# app in a child (spawn), never at boot. BusyBox ash + curl. Its last line says how it went, for the app:
#   ok BUILDING NEW | net | auth | server CODE | config
# 1. Each requests/ID.req (the app's: id= book= dir= minutes= model=): the book's text goes up once (the Reader's
#    cache dir as a .tar.gz: meta, toc, ch/*.blk; the server reads .blk itself), then POST /stories (ID is the
#    story's id: sending it twice makes one story). Sent → ID.sent. requests/ID.cancel → DELETE /stories/ID.
# 2. GET /stories.tsv → storytime/server.tsv (every story the server has for us, its status and stage).
# 3. Each done story not here yet → its EPUB into storytime/books/ (out of the Reader's Books: Storytime opens it) and
#    stories/ID.tsv (its row, then the file's path): the app's shelf.
# Illustrated (2026-11-09, docs/proposal-illustrated.md): a request with kind=booklet goes to POST /booklets; GET
# /booklets.tsv → server-booklets.tsv; a done booklet → booklets/ID/ (pictures.tsv, N.jpg, cover.jpg, then booklet.tsv,
# its row); GET /styles.tsv and each style's sample, once a day. Until ABVStudio has these, their 404s are quiet.
D=${KAPPS_HOME:-/mnt/us/rossini}
S=$D/storytime
OUT=${STORY_BOOKS:-$S/books}   # (not in documents/ or books/: the Reader stays clean, the user 2026-11-06)
mkdir -p "$S/requests" "$S/stories" "$S/covers" "$S/booklets" "$S/styles" "$OUT"
LOCK=$S/.sync.lock
# (the lock holds its owner's pid: a live owner keeps it however long it runs, a dead one's is
# taken at once. Until 2026-11-12 it was taken after 10 minutes, though a sync with stories to fetch can run longer)
if ! mkdir "$LOCK" 2>/dev/null; then
	o=$(cat "$LOCK/pid" 2>/dev/null)
	if [ -n "$o" ]; then
		tr '\0' ' ' 2>/dev/null < "/proc/$o/cmdline" | grep -q storytime-sync && { echo "busy"; exit 0; }
	elif [ -z "$(find "$LOCK" -mmin +10 2>/dev/null)" ]; then echo "busy"; exit 0; fi
	rm -rf "$LOCK"; mkdir "$LOCK" 2>/dev/null || { echo "busy"; exit 0; }
fi
echo $$ > "$LOCK/pid"
trap 'rm -rf "$LOCK"' EXIT

# Nothing is sent until config/storytime.env exists (STORY_URL, default https://api.abvstudio.net/storytime: the API
# beside the LLM's /v1, the same keys; STORY_KEY, else llm.env's API_KEY). After a 401/403
# nothing more is sent until that file changes: abvstudio.net bans an address after a few refused logins, which
# blocks every abvstudio.net site from home for an hour (NOTES 2026-11-03, todo-sync's rule).
# (the keys' files are root's since 2026-11-12, in ROSSINI_SECRETS: the app moves them there from config/, where one
# put again over USB is the newer: cfg.h secret_path)
SEC=${ROSSINI_SECRETS:-/var/local/rossini}
sec() { if [ -f "$D/config/$1" ]; then echo "$D/config/$1"; else echo "$SEC/$1"; fi; }
CONF=$(sec storytime.env)
[ -f "$CONF" ] || { echo "config"; exit 0; }
STORY_URL=; STORY_KEY=
. "$CONF"
[ -z "$STORY_KEY" ] && STORY_KEY=$(sed -n 's/^API_KEY=//p' "$(sec llm.env)" 2>/dev/null)
URL=${STORY_URL:-https://api.abvstudio.net/storytime}
[ -z "$STORY_KEY" ] && { echo "config"; exit 0; }
CONF_ID=$(stat -c '%i %s %Y' "$CONF" "$(sec llm.env)" 2>/dev/null | tr '\n' ' ')
[ -f "$S/auth-refused" ] && [ "$(cat "$S/auth-refused")" = "$CONF_ID" ] && { echo "auth"; exit 0; }
rm -f "$S/auth-refused"
H="$S/.curl-headers"   # the key in a file, never on a command line (ps shows those)
umask 077; printf 'Authorization: Bearer %s\n' "$STORY_KEY" > "$H"; umask 022

fail=   # the first thing that went wrong: net, auth, server CODE
code() {   # METHOD PATH [curl args…]: prints the HTTP status (000: no answer)
	m=$1; p=$2; shift 2
	curl -sS -m 120 --connect-timeout 15 -H @"$H" -X "$m" -o "$S/.body" -w '%{http_code}' "$@" "$URL$p" 2>"$S/.curl.err" ||
		echo 000
}
bad() {   # STATUS: remember the first failure
	[ -n "$fail" ] && return
	case "$1" in 000*) fail=net ;; 401|403) fail=auth ;; *) fail="server $1" ;; esac
}
val() { sed -n "s/^$1=//p" "$2" | head -1; }

# 1. requests
for r in "$S"/requests/*.cancel; do
	[ -f "$r" ] || continue
	id=$(basename "$r" .cancel)
	what=stories
	grep -qs '^kind=booklet' "$S/requests/$id.sent" "$S/requests/$id.req" && what=booklets
	c=$(code DELETE "/$what/$id")
	case "$c" in 2*|404) rm -f "$r" "$S/requests/$id.req" "$S/requests/$id.sent" ;; *) bad "$c" ;; esac
done
for r in "$S"/requests/*.req; do
	[ -f "$r" ] && [ -z "$fail" ] || continue
	id=$(basename "$r" .req); book=$(val book "$r"); dir=$(val dir "$r")
	c=$(code GET "/books/$book")
	if [ "$c" = 404 ]; then
		[ -d "$dir/ch" ] || { echo "error=the book's text is gone ($dir)" >> "$r"; continue; }
		(cd "$dir" && tar cf - meta toc ch) | gzip > "$S/.book.tgz"
		c=$(code PUT "/books/$book" -H 'Content-Type: application/gzip' --data-binary @"$S/.book.tgz")
		rm -f "$S/.book.tgz"
		case "$c" in 2*) ;; *) bad "$c"; continue ;; esac
	elif [ "${c#2}" = "$c" ]; then bad "$c"; continue; fi
	if [ "$(val kind "$r")" = booklet ]; then   # Illustrated: the style (none: suited to the book), the agent picks the rest
		st=$(val style "$r")
		printf '{"id":"%s","book":"%s"%s,"model":"%s"}' "$id" "$book" "${st:+,\"style\":\"$st\"}" "$(val model "$r")" \
			> "$S/.post.json"
		c=$(code POST /booklets -H 'Content-Type: application/json' --data-binary @"$S/.post.json")
		sed -i '/^error=/d' "$r"
		case "$c" in
		2*) mv "$r" "$S/requests/$id.sent" ;;
		404|405) echo "error=ABVStudio can't illustrate books yet: it waits" >> "$r" ;;   # (quiet: the server's side isn't up)
		*) bad "$c" ;;
		esac
		continue
	fi
	printf '{"id":"%s","book":"%s","minutes":%s,"model":"%s"}' "$id" "$book" "$(val minutes "$r")" "$(val model "$r")" \
		> "$S/.post.json"
	c=$(code POST /stories -H 'Content-Type: application/json' --data-binary @"$S/.post.json")
	case "$c" in 2*) mv "$r" "$S/requests/$id.sent" ;; *) bad "$c" ;; esac
done

# 2. the server's list (TSV; empty fields are "-"): id status stage progress book book_title author minutes model
#    title teaser words created finished error cover (1: GET /stories/ID/cover has its picture, a grey JPEG) updated
#    (when the finished story last changed: its text, cover or pictures) mode kind pictures picture_model (its page's
#    details)
if [ -z "$fail" ] || [ "$fail" = "server 409" ]; then
	c=$(code GET /stories.tsv)
	case "$c" in 2*) mv "$S/.body" "$S/server.tsv" ;; *) bad "$c" ;; esac
fi

# 3. finished stories: fetched once, and again when the server's copy changed (new pictures: its "updated")
new=0
if [ -z "$fail" ] && [ -f "$S/server.tsv" ]; then
	awk -F'\t' '$2 == "done" { print $1 "\t" $17 "\t" $10 }' "$S/server.tsv" > "$S/.done"
	while IFS= read -r line; do
		id=${line%%	*}; rest=${line#*	}; upd=${rest%%	*}; title=${rest#*	}
		[ -f "$S/deleted/$id" ] && continue   # (deleted here: not again)
		old=
		if [ -f "$S/stories/$id.tsv" ]; then
			old=$(sed -n 2p "$S/stories/$id.tsv")
			if [ "$(head -1 "$S/stories/$id.tsv" | cut -f17)" = "$upd" ]; then   # the same story: its row kept current
				row=$(awk -F'\t' -v id="$id" '$1 "" == id ""' "$S/server.tsv")
				[ "$(head -1 "$S/stories/$id.tsv")" = "$row" ] ||
					{ printf '%s\n%s\n' "$row" "$old" > "$S/stories/$id.tsv.tmp" && mv "$S/stories/$id.tsv.tmp" "$S/stories/$id.tsv"; }
				continue
			fi
		fi
		name=$(printf '%s' "$title" | tr -d '/\\:*?"<>|' | cut -c1-80)
		f="$OUT/${name:-Story} ($(printf '%s' "$id" | cut -c1-6)).epub"
		c=$(code GET "/stories/$id/epub")
		case "$c" in
		2*) [ -n "$old" ] && [ "$old" != "$f" ] && rm -f "$old"
		    mv "$S/.body" "$f"
		    rm -f "$S/covers/$id.jpg"   # (its cover again too)
		    { awk -F'\t' -v id="$id" '$1 "" == id ""' "$S/server.tsv"; echo "$f"; } > "$S/stories/$id.tsv.tmp"
		    mv "$S/stories/$id.tsv.tmp" "$S/stories/$id.tsv"
		    rm -f "$S/requests/$id.sent" "$S/requests/$id.req"
		    new=$((new + 1)) ;;
		*) bad "$c" ;;
		esac
	done < "$S/.done"
	rm -f "$S/.done"
	# covers: a finished story's picture, once the server has one (it can come after the story)
	awk -F'\t' '$2 == "done" && $16 == "1" { print $1 }' "$S/server.tsv" | while IFS= read -r id; do
		[ -f "$S/stories/$id.tsv" ] && [ ! -f "$S/covers/$id.jpg" ] || continue
		c=$(code GET "/stories/$id/cover")
		case "$c" in 2*) mv "$S/.body" "$S/covers/$id.jpg"; echo "cover $id" >&2 ;; esac
	done
fi
# 4. Illustrated: the list, the done booklets (once, and again when "updated" changes), the styles and their samples.
#    booklets.tsv: id status stage progress book book_title author pictures style title created finished error cover
#    updated picture_model; pictures.tsv: n chapter para_from para_to chapter_title who place caption passage
if [ -z "$fail" ]; then
	c=$(code GET /booklets.tsv)
	case "$c" in 2*) mv "$S/.body" "$S/server-booklets.tsv" ;; 404|405) rm -f "$S/server-booklets.tsv" ;; *) bad "$c" ;; esac
fi
if [ -z "$fail" ] && [ -f "$S/server-booklets.tsv" ]; then
	awk -F'\t' '$2 == "done" { print $1 "\t" $15 "\t" $14 }' "$S/server-booklets.tsv" > "$S/.done"
	while IFS= read -r line; do
		id=${line%%	*}; rest=${line#*	}; upd=${rest%%	*}; cov=${rest#*	}
		[ -f "$S/deleted/$id" ] && continue
		B="$S/booklets/$id"
		row=$(awk -F'\t' -v id="$id" '$1 "" == id ""' "$S/server-booklets.tsv")
		if [ -f "$B/booklet.tsv" ] && [ "$(cut -f15 "$B/booklet.tsv")" = "$upd" ]; then   # the same: its row kept current
			[ "$(cat "$B/booklet.tsv")" = "$row" ] || printf '%s\n' "$row" > "$B/booklet.tsv"
			continue
		fi
		T="$S/booklets/.$id.tmp"; rm -rf "$T"; mkdir -p "$T"
		c=$(code GET "/booklets/$id/pictures.tsv")
		case "$c" in 2*) mv "$S/.body" "$T/pictures.tsv" ;; *) bad "$c"; rm -rf "$T"; continue ;; esac
		ok=1
		for n in $(cut -f1 "$T/pictures.tsv"); do
			case "$n" in *[!0-9]*|'') continue ;; esac
			c=$(code GET "/booklets/$id/pictures/$n")
			case "$c" in 2*) mv "$S/.body" "$T/$n.jpg" ;; *) bad "$c"; ok=; break ;; esac
		done
		[ -n "$ok" ] || { rm -rf "$T"; continue; }
		if [ "$cov" = 1 ]; then
			c=$(code GET "/booklets/$id/cover")
			case "$c" in 2*) mv "$S/.body" "$T/cover.jpg" ;; esac
		fi
		printf '%s\n' "$row" > "$T/booklet.tsv"
		rm -rf "$B"; mv "$T" "$B"
		rm -f "$S/requests/$id.sent" "$S/requests/$id.req"
		new=$((new + 1))
	done < "$S/.done"
	rm -f "$S/.done"
fi
if [ -z "$fail" ] && { [ ! -f "$S/styles.tsv" ] || [ -n "$(find "$S/styles.tsv" -mmin +1440 2>/dev/null)" ]; }; then
	c=$(code GET /styles.tsv)
	case "$c" in 2*) mv "$S/.body" "$S/styles.tsv" ;; esac   # (404: not yet; the app has its own list)
fi
if [ -z "$fail" ] && [ -f "$S/styles.tsv" ]; then
	cut -f1 "$S/styles.tsv" | while IFS= read -r st; do
		case "$st" in *[!A-Za-z0-9_-]*|'') continue ;; esac
		[ -f "$S/styles/$st.jpg" ] && continue
		c=$(code GET "/styles/$st.jpg")
		case "$c" in 2*) mv "$S/.body" "$S/styles/$st.jpg" ;; esac
	done
fi
rm -f "$S/.body" "$S/.post.json" "$H"
[ "$fail" = auth ] && echo "$CONF_ID" > "$S/auth-refused"
[ -n "$fail" ] && { echo "storytime-sync: $fail ($(head -c 200 "$S/.curl.err" 2>/dev/null))" >&2; echo "$fail"; exit 0; }
new=$((new + $(find "$S/covers" -newer "$S/server.tsv" -name '*.jpg' 2>/dev/null | wc -l)))   # (a new cover: redraw)
building=$(cat "$S/server.tsv" "$S/server-booklets.tsv" 2>/dev/null | awk -F'\t' '$2 != "done" && $2 != "failed" && $2 != "cancelled"' | wc -l)
echo "ok $building $new"
