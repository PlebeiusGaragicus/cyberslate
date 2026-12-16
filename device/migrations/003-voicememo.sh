#!/bin/sh
# cyberslate/migrations/003-voicememo.sh — migrates recordings from the standalone Voice Memo app into Journal: moves
# each /mnt/us/cyberslate/memos/NAME.wav (with optional transcript NAME.txt) to journal/audio/NAME.wav and appends a
# journal/journal.jsonl entry ({"date","time","text","audio","secs"[,"heard":1]}). Run once on the Kindle by the
# deploy's swap, our app closed. Moves and never overwrites; a memo whose name isn't a timestamp or whose target
# already exists stays in place. Accepts NAME as YYYYMMDD.HHMM (-2, -3 … for multiples in a minute) or
# YYYY-MM-DD-HHMMSS.
H=${CYBERSLATE_HOME:-/mnt/us/cyberslate}
M=$H/memos J=$H/journal
[ -d "$M" ] || { echo "no memos"; exit 0; }
if [ -e "$J" ] && [ ! -e "$J/.pyapp" ]; then echo "$J is there and isn't an app's data folder: nothing moved"; exit 1; fi
mkdir -p "$J/audio" && : > "$J/.pyapp"
# (a last line with no newline at its end would run into the first one added)
[ -s "$J/journal.jsonl" ] && [ -n "$(tail -c1 "$J/journal.jsonl")" ] && echo >> "$J/journal.jsonl"
n=0
for w in "$M"/*.wav; do
	[ -f "$w" ] || continue
	name=${w##*/}; name=${name%.wav}
	case $name in
	[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9].[0-9][0-9][0-9][0-9]*)
		d="$(echo "$name" | cut -c1-4)-$(echo "$name" | cut -c5-6)-$(echo "$name" | cut -c7-8)"
		t="$(echo "$name" | cut -c10-11):$(echo "$name" | cut -c12-13)" ;;
	[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]-[0-9][0-9][0-9][0-9][0-9][0-9])
		d=$(echo "$name" | cut -c1-10)
		t="$(echo "$name" | cut -c12-13):$(echo "$name" | cut -c14-15)" ;;
	*) echo "left: $w (its name isn't a time)"; continue ;;
	esac
	if [ -e "$J/audio/$name.wav" ]; then echo "left: $w (its new place is taken)"; continue; fi
	# its length from the header (cyberslate-mic's: the rate at 24, the data's bytes at 40; 16-bit mono)
	rate=$(od -An -tu4 -j24 -N4 "$w" 2>/dev/null | tr -d ' ') bytes=$(od -An -tu4 -j40 -N4 "$w" 2>/dev/null | tr -d ' ')
	secs=$(awk -v b="${bytes:-0}" -v r="${rate:-0}" 'BEGIN { printf "%.1f", (r + 0 > 0 ? b / (2 * r) : 0) }')
	[ -n "$secs" ] || secs=0
	text= heard=
	if [ -s "$M/$name.txt" ]; then
		text=$(tr '\r\n\t' '   ' < "$M/$name.txt" | sed 's/  */ /g;s/^ //;s/ $//;s/\\/\\\\/g;s/"/\\"/g')
		[ -n "$text" ] && heard=',"heard":1'
	fi
	mv "$w" "$J/audio/$name.wav" || { echo "left: $w (couldn't be moved)"; continue; }
	printf '{"date":"%s","time":"%s","text":"%s","audio":"%s.wav","secs":%s%s}\n' "$d" "$t" "$text" "$name" "$secs" "$heard" >> "$J/journal.jsonl"
	rm -f "$M/$name.txt"
	echo "memo $name ($secs s) -> Journal, $d $t"
	n=$((n + 1))
done
rmdir "$M" 2>/dev/null && echo "removed (empty): $M"
echo "$n memos moved into Journal"
