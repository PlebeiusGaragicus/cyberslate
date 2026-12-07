#!/bin/sh
# transcribe.sh — a recording made text by ABVStudio's transcripts (2026-12-05, the user: "send the entire transcript
# into our agent … we might skip an entire podcast and not have to listen to it but still get the knowledge"; "I might
# have an audiobook that I sideloaded that doesn't have a web URL so we need to be able to send large audio files").
# Deployed as /mnt/us/rossini/transcribe.sh; run by transcript.c, one at a time.
#
#   transcribe.sh DIR      DIR (cache/books/listen-HASH) holds `files` ("BOOK_SECONDS TAB PATH" a line: where each
#                          file starts in the whole; an M4B's parts are one file) and `meta` (url=: an episode's address,
#                          for one file: the Studio fetches it, so nothing is uploaded; if it can't, the file is sent).
#   ROSSINI_TR_KEY, ROSSINI_TR_BASE (https://api.abvstudio.net/transcripts) in the environment.
#
# Each file: sent in 32 MB pieces (uploads; a piece cut off is sent again from where the Studio says it stands, even
# from a later run: DIR/upload-N keeps the upload's id), then a job; its sentences come when it is done, moved by the
# file's start. DIR/status says where it is, one line: "uploading PCT", "fetching PCT", "waiting", "transcribing PCT",
# "done", "failed WHY" (PCT of the whole). At the end DIR/sentences.tsv: "START END TEXT" a line, seconds from the
# whole's start. The key goes to curl in a header file, never on a command line.
D=$1
B=${ROSSINI_TR_BASE:-https://api.abvstudio.net/transcripts}
PIECE_MB=32
[ -d "$D" ] && [ -f "$D/files" ] || { echo "no $D/files"; exit 2; }
H=$D/.h
umask 077
printf 'Authorization: Bearer %s\n' "$ROSSINI_TR_KEY" > "$H"
trap 'rm -f "$H" "$D/.body" "$D/.out"' EXIT
say() { echo "$*" > "$D/status.tmp" && mv "$D/status.tmp" "$D/status"; }
fail() { say "failed $*"; echo "$*"; exit 1; }
field() { sed -n "s/.*\"$1\": *\"\{0,1\}\([^\",}]*\).*/\1/p" | head -1; }   # a JSON answer's first "KEY": value
api() {   # METHOD PATH [curl args…]: the answer in $D/.out, its status echoed (000: no connection)
	m=$1 p=$2
	shift 2
	n=0
	while :; do
		c=$(curl -sS -m 120 -H @"$H" -X "$m" -o "$D/.out" -w '%{http_code}' "$@" "$B$p" 2>/dev/null)
		case "$c" in 000|5*) n=$((n + 1)); [ $n -ge 4 ] && break; sleep $((n * 5)); continue ;; esac
		break
	done
	echo "$c"
}
json_str() { printf '%s' "$1" | sed 's/\\/\\\\/g; s/"/\\"/g'; }
TITLE=$(sed -n 's/^title=//p' "$D/meta" | head -1)
URL=$(sed -n 's/^url=//p' "$D/meta" | head -1)
NF=$(grep -c . "$D/files")
# (sizes summed and shares worked out in awk: the Kindle's shell counts in 32 bits)
bytes() { while IFS='	' read -r st f; do [ -f "$f" ] && wc -c < "$f"; done | awk '{ t += $1 } END { printf "%.0f", t }'; }
pct() { awk -v a="$1" -v t="$2" 'BEGIN { printf "%d", (t > 0 ? a * 100 / t : 0) }'; }   # (in brackets: awk's printf … > is a file)
TOTAL=$(bytes < "$D/files")
: > "$D/sentences.part"
i=0
while IFS='	' read -r start f <&3; do
	i=$((i + 1))
	job=$(cat "$D/job-$i" 2>/dev/null)
	if [ -z "$job" ] && [ -n "$URL" ] && [ "$NF" = 1 ] && [ ! -f "$D/url-failed" ]; then   # the Studio fetches it
		c=$(api POST /jobs -H 'Content-Type: application/json' -d "{\"url\": \"$(json_str "$URL")\", \"title\": \"$(json_str "$TITLE")\"}")
		[ "$c" = 202 ] && job=$(field id < "$D/.out") && echo "$job" > "$D/job-$i"
	fi
	if [ -z "$job" ]; then   # sent from here, in pieces
		[ -f "$f" ] || fail "its file isn't here: $f"
		size=$(wc -c < "$f")
		[ "$size" -lt 2000000000 ] || fail "a file of 2 GB or more: $f"
		up=$(cat "$D/upload-$i" 2>/dev/null) got=0
		if [ -n "$up" ]; then
			c=$(api GET "/uploads/$up")
			if [ "$c" = 200 ]; then got=$(field got < "$D/.out"); else up=""; fi
		fi
		if [ -z "$up" ]; then
			c=$(api POST /uploads -H 'Content-Type: application/json' -d "{\"size\": $size, \"name\": \"$(json_str "$(basename "$f")")\"}")
			[ "$c" = 201 ] || fail "the Studio answered $c: $(head -c 200 "$D/.out")"
			up=$(field id < "$D/.out") got=0
			echo "$up" > "$D/upload-$i"
		fi
		done_before=$(head -n $((i - 1)) "$D/files" | bytes)   # (the files before this one, for PCT)
		while [ "$got" -lt "$size" ]; do
			say "uploading $(pct "$(awk -v a="$done_before" -v b="$got" 'BEGIN { printf "%.0f", a + b }')" "$TOTAL")"
			[ $((got % (1024 * 1024))) = 0 ] || fail "the upload stands at $got, not a whole MB"
			dd if="$f" bs=1048576 skip=$((got / 1048576)) count=$PIECE_MB 2>/dev/null > "$D/.body"
			c=$(api PUT "/uploads/$up?offset=$got" -H 'Content-Type: application/octet-stream' --data-binary @"$D/.body")
			case "$c" in
			200|409) got=$(field got < "$D/.out") ;;
			*) fail "a piece wasn't taken ($c): $(head -c 200 "$D/.out")" ;;
			esac
		done
		c=$(api POST /jobs -H 'Content-Type: application/json' -d "{\"upload\": \"$up\", \"title\": \"$(json_str "$TITLE")\"}")
		[ "$c" = 202 ] || fail "the Studio answered $c: $(head -c 200 "$D/.out")"
		job=$(field id < "$D/.out")
		echo "$job" > "$D/job-$i"
		rm -f "$D/upload-$i"
	fi
	while :; do   # the job, till it's done
		c=$(api GET "/jobs/$job")
		[ "$c" = 200 ] || { rm -f "$D/job-$i"; fail "the job is gone ($c)"; }
		state=$(field state < "$D/.out") pct=$(field progress < "$D/.out")
		whole=$(( ((i - 1) * 100 + ${pct:-0}) / NF ))
		case "$state" in
		done) break ;;
		failed)
			why=$(field error < "$D/.out")
			rm -f "$D/job-$i"
			if [ -n "$URL" ] && [ ! -f "$D/url-failed" ] && [ -f "$f" ]; then   # (the address didn't do: sent from here instead)
				: > "$D/url-failed"
				echo "the Studio couldn't fetch it ($why): sending it"
				exec sh "$0" "$D"
			fi
			fail "$why" ;;
		fetching) say "fetching $whole" ;;
		transcribing) say "transcribing $whole" ;;
		*) say "waiting" ;;
		esac
		sleep 3
	done
	c=$(api GET "/jobs/$job/sentences")
	[ "$c" = 200 ] || fail "its sentences didn't come ($c)"
	# {"seconds": S, "sentences": [{"start": A, "end": B, "text": "…"}, …]} → START TAB END TAB TEXT, moved by the file's
	# start (a sentence an object: one a line at its "{"; awk: the text's escapes undone, but for \t \n: a sentence is
	# one line)
	tr -d '\n' < "$D/.out" | tr '{' '\n' | awk -v off="$start" '
		match($0, /"start": *[-0-9.]+/) {
			s = substr($0, RSTART, RLENGTH); sub(/.*: */, "", s)
			e = $0; if (match(e, /"end": *[-0-9.]+/)) { e = substr(e, RSTART, RLENGTH); sub(/.*: */, "", e) } else e = s
			t = $0; if (!match(t, /"text": *"([^"\\]|\\.)*"/)) next
			t = substr(t, RSTART, RLENGTH); sub(/^"text": *"/, "", t); sub(/"$/, "", t)
			gsub(/\\n|\\t/, " ", t); gsub(/\\"/, "\"", t); gsub(/\\\\/, "\\", t)
			printf "%.2f\t%.2f\t%s\n", s + off, e + off, t
		}' >> "$D/sentences.part"
	api DELETE "/jobs/$job" > /dev/null
	rm -f "$D/job-$i"
done 3< "$D/files"
mv "$D/sentences.part" "$D/sentences.tsv"
rm -f "$D/url-failed"
say done
echo "done: $(grep -c . "$D/sentences.tsv") sentences"
