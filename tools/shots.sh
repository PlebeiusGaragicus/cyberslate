#!/bin/sh
# shots.sh — every CyberSlate screen that opens by name, drawn on the Mac by the real code and saved as PNGs,
# for pixel-diff checks before and after a change.
#
#   tools/shots.sh OUT_DIR [NAME…]           draw (all of LIST below, or the NAMEs given) into OUT_DIR/NAME.png
#   tools/shots.sh --compare DIR_A DIR_B     which PNGs differ (by their pixels' bytes), which are missing
#   tools/shots.sh --env DIR                 only make what the screens see, in DIR (the faked tools, the seed as
#                                                    DIR/home, the battery), and print it as VAR=value lines: for
#                                                    tools/drive.py's driven sessions (the guide, tests); DIR is the
#                                                    caller's to remove
#
# A NAME is an app or a deep link (`rossini APP`: chat, todo:item:3, storytime:new), APP+SCREEN… (a screen further in pushed
# over it: cyberslate.c's prog_inner_screen names), or one of entry()'s below (a screen drawn with CYBERSLATE_… settings: a book open in
# the Reader, a list's second page, …). Its file: the name with `:` and `+` as `-`.
#
# Needs BUILD_DIR/cyberslate-host (tools/build.sh --host BUILD_DIR; BUILD_DIR defaults to .build/cyberslate).
# What the screens see: the Basic's panel (1072x1448 @ 300), a fake `date` of the Kindle's tools (lipc-get-prop and
# friends answer fixed values; no network: curl fails at once), a home that holds only SEED (default tools/shots-seed:
# invented calendars, to-dos, a journal, chats, books, audiobooks, podcasts, papers, stories, photos, so the lists are
# full and page; tools/shots-seed-gen.py makes most of it; SEED=/nonexistent: an empty home), each screen its own fresh
# copy, and a FIXED CLOCK (SHOT_NOW, an epoch; default 2026-11-12 10:30 Pacific: cyberslate-host's time() is that; the
# seed's dates are written around it), so two runs of the same code give the same pixels.
# Typical: tools/shots.sh .build/shots/before; (change code; build --host); tools/shots.sh
# .build/shots/after; tools/shots.sh --compare .build/shots/before .build/shots/after
ROOT=$(cd "$(dirname "$0")/.." && pwd)
if [ "$1" = --compare ]; then
	A=${2:?usage: tools/shots.sh --compare DIR_A DIR_B} B=${3:?usage: tools/shots.sh --compare DIR_A DIR_B}
	n=0 d=0
	for f in "$A"/*.png; do
		b=$B/${f##*/}
		n=$((n + 1))
		if [ ! -f "$b" ]; then echo "missing in $B: ${f##*/}"; d=$((d + 1))
		elif ! cmp -s "$f" "$b"; then echo "differs: ${f##*/}"; d=$((d + 1)); fi
	done
	for f in "$B"/*.png; do [ -f "$A/${f##*/}" ] || { echo "only in $B: ${f##*/}"; d=$((d + 1)); }; done
	echo "$n screens, $d differ"
	[ $d = 0 ]
	exit
fi
ENVDIR=
if [ "$1" = --env ]; then ENVDIR=${2:?usage: tools/shots.sh --env DIR}; mkdir -p "$ENVDIR"; set -- "$ENVDIR/unused"; fi
OUT=${1:?usage: tools/shots.sh OUT_DIR [NAME…]}
shift
BUILD=${BUILD_DIR:-$ROOT/.build/cyberslate}
BIN=$BUILD/cyberslate-host
[ -x "$BIN" ] || { echo "no $BIN: run tools/build.sh --host $BUILD" >&2; exit 1; }
LIST="apps apps-page2 apps:utilities chat calendar todo journal day today screensaver sync startup wifi wifi-net ssh bluetooth
	battery keyboard hotspot wordmark blockclock messages whitenoise bitchat papers reader audiobooks podcasts storytime
	storytime:new photos eyeball news quizme mempool
	apps:info:calendar apps:info:messages calendar-week calendar-week-next calendar-day-sat todo:item:3 todo:settings calendar:settings blockclock:settings quizme:settings
	apps+bookchat apps+bookchat+bookchat_more chat-typing chat+bookchat chat+bookchat_books
	reader-page2 reader+book reader+book_sheet reader-read reader-picture reader-menu reader-aa reader-jump reader-toc
	reader-light reader-listen reader-player reader-sleep reader-voice chat-voice chat-voices chat-voices-nokey
	audiobooks-page2 audiobooks-playing audiobooks+audiobook audiobooks+audiobook+audiobook_contents
	audiobooks+audiobook+audiobook_sleep audiobooks+audiobook+audiobook_light audiobooks+audiobook+audiobook_headphones
	audiobooks+audiobook_actions audiobook-back audiobook-wayback audiobook-add audiobooks+audiobook_source audiobook-add-own youtube audiobook-doze podcasts-bookmarks
	podcasts-shows podcasts-playing podcasts+podcast_show podcasts+podcast_notes podcasts+podcast_actions podcast-search
	podcasts+audiobook podcasts+audiobook+audiobook_contents podcasts+audiobook+audiobook_effects podcast-doze
	podcast-nocontents podcasts+audiobook+player_mark ssh+ssh_share ssh-share-key ssh-share-qr ssh-share-forget bookmark-card-delete
	storytime:pick storytime:story:st03 photos:album:alb01 photos:album:alb01:1 bitchat+bitchat_name
	quizme+qdeck quizme+qdeck+qcard quizme+qdeck+qcard+qanswer quizme+qnew apps+lock apps+lock+power_menu apps+power_menu apps+power_menu+power_opts apps+screenshot apps+screenshot+markup button lock-today lock-pattern lock-pin unlock unlock+unlock_set unlock+unlock_check unlock-pin unlock-pin-set unlock-pin-check nightshift vibecode vibecode+ticket vibecode+ticket+ticket_more vibecode-new vibecode-new-shot hidden about providers cover wallet example apps:info:example webconfig webconfig-direct piggyback
	pinknoise pinknoise-mix pinknoise-five pinknoise-mixes pinknoise-timer pinknoise-doze pinknoise-headphones
	butler apps:info:butler apps:info:bluetooth
	localsend localsend+localsend_receive localsend+localsend_receive+localsend_ask
	studio studio-system
	logic logic+practice logic+problem:sy-follows:2 logic+problem:ev-cards:1 logic+problem:fa-name:5
	sleep-today sleep-blockclock sleep-mempool"
# (the first 31: every app by its name; the rest: screens further in, which the seed fills; sleep-MODE: a sleep screen
# as `rossini sleepscreen MODE --png` draws it, Python apps' faces too)
# (not in LIST: apps:status, the quick-settings panel: its sync arrows turn with the clock, so two runs differ there;
# bitchat-demo, bitchat-dm, bitchat-wipe, Bitchat's made-up conversation: its messages' times are the real clock's)
[ $# -gt 0 ] && LIST=$*
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
if [ -n "$ENVDIR" ]; then W=$(cd "$ENVDIR" && pwd)
else
	W=$(mktemp -d) && [ -d "$W" ] || { echo "no temporary folder" >&2; exit 1; }
	trap 'rm -rf "$W"' EXIT
fi
H=$W/home

# A name of LIST → A, what `cyberslate-host shot` is asked for (the name itself unless it is here: an app, a deep link, or
# APP+SCREEN… for cyberslate.c's prog_inner_screen names), and E, the settings it is drawn with (VAR=value words, no spaces: what
# the screens' previews read). $H is the home, $BOOK the seed's ingested book (its cache folder's name, its sha256)
entry() {
	A=$1 E=
	R="CYBERSLATE_READER_DIR=$H/cache/books/$BOOK CYBERSLATE_READER_SHA=$BOOK"
	case $1 in
	apps-page2) A=apps E="CYBERSLATE_APPS_PAGE=2" ;;   # (Apps' second page: the Vibe code app, then the vibe-coded apps)
	lock-pattern) A=apps+lock E="CYBERSLATE_LOCK_MODE=pattern CYBERSLATE_SLEEP_FRAME=$OUT/today.png" ;;
	lock-pin) A=apps+lock E="CYBERSLATE_LOCK_MODE=pin CYBERSLATE_SLEEP_FRAME=$OUT/today.png" ;;   # (the PIN's keypad)
	unlock-pin) A=unlock E="CYBERSLATE_LOCK_MODE=pin" ;;
	unlock-pin-set) A=unlock+unlock_set E="CYBERSLATE_LOCK_MODE=pin" ;;
	unlock-pin-check) A=unlock+unlock_check E="CYBERSLATE_LOCK_MODE=pin" ;;
	lock-today) A=apps+lock E="CYBERSLATE_SLEEP_FRAME=$OUT/today.png" ;;   # (the sleep frame: today.png, drawn earlier in LIST)
	wifi-net) A=wifi+wifinet E="CYBERSLATE_WIFINET=3" ;;   # (a saved network's page: Ferry Cafe, in range, not joined)
	webconfig-direct) A=webconfig E="CYBERSLATE_WEBCONFIG_DIRECT=1" ;;
	studio-system) A=studio E="CYBERSLATE_VIEW=system" ;;   # (Settings › Studio, its System tab: the machine's tiles; an invented Studio)
	calendar-week) A=calendar E="CYBERSLATE_VIEW=week" ;;
	calendar-week-next) A=calendar E="CYBERSLATE_VIEW=week CYBERSLATE_DATE=2026-11-17" ;;
	calendar-day-sat) A=calendar E="CYBERSLATE_VIEW=day CYBERSLATE_DATE=2026-11-14" ;;
	chat-typing) A=apps+bookchat E="CYBERSLATE_KB=1 CYBERSLATE_TYPE=fathoms" ;;
	chat-voice) A=chat+bookchat+bookchat_speed ;;   # (the ▾ card: speed, Voice)
	chat-voices) A=chat+bookchat+bookchat_speed E="CYBERSLATE_BOT_VOICE=1 CYBERSLATE_READER_STUDIO=1" ;;   # (Read Along's picker for the Bot)
	chat-voices-nokey) A=chat+bookchat+bookchat_speed E="CYBERSLATE_BOT_VOICE=1 CYBERSLATE_READER_STUDIO=0" ;;
	reader-page2) A=reader E="CYBERSLATE_PAGE=2" ;;
	reader-read) A=reader+reader E=$R ;;
	reader-picture) A=reader+reader E="$R CYBERSLATE_READER_CHAPTER=4" ;;
	reader-menu) A=reader+reader E="$R CYBERSLATE_READER_MENU=1" ;;
	reader-aa) A=reader+reader E="$R CYBERSLATE_READER_MENU=2" ;;
	reader-jump) A=reader+reader E="$R CYBERSLATE_READER_MENU=1 CYBERSLATE_READER_JUMP=0.6" ;;
	reader-toc) A=reader+reader+reader_toc E=$R ;;
	reader-light) A=reader+reader E="$R CYBERSLATE_READER_LIGHT=1" ;;
	reader-listen) A=reader+reader E="$R CYBERSLATE_READER_LISTEN=1" ;;
	reader-player) A=reader+reader E="$R CYBERSLATE_READER_LISTEN=2 CYBERSLATE_READER_PLAYER=1" ;;
	reader-sleep) A=reader+reader+listen_sleep E="$R CYBERSLATE_READER_LISTEN=1 CYBERSLATE_READER_PLAYER=1" ;;
	reader-voice) A=reader+reader E="$R CYBERSLATE_READER_VOICE=1" ;;
	audiobooks-page2) A=audiobooks E="CYBERSLATE_PAGE=1" ;;
	pinknoise-mix) A=pinknoise E="CYBERSLATE_PN_MIX=fire:70,crickets:50,wind:20 CYBERSLATE_PN_PLAYING=1 CYBERSLATE_PN_TIMER=45" ;;   # (Pink Noise: a mix playing, the timer set)
	pinknoise-five) A=pinknoise E="CYBERSLATE_PN_MIX=rain:80,thunder:60,ocean:40,birds:30,cafe:100" ;;   # (… the most: the rest grey)
	pinknoise-mixes) A=pinknoise+pn_mixes E="CYBERSLATE_PN_MIX=fire:70,crickets:50,wind:20 CYBERSLATE_PN_PLAYING=1" ;;
	pinknoise-timer) A=pinknoise+pn_timer E="CYBERSLATE_PN_MIX=fire:70,crickets:50,wind:20 CYBERSLATE_PN_PLAYING=1 CYBERSLATE_PN_TIMER=45" ;;
	pinknoise-doze) A=pinknoise+pn_doze E="CYBERSLATE_PN_MIX=fire:70,crickets:50,wind:20 CYBERSLATE_PN_PLAYING=1" ;;
	pinknoise-headphones) A=pinknoise+pn_headphones E="CYBERSLATE_PN_MIX=fire:70,crickets:50,wind:20 CYBERSLATE_PN_PLAYING=1" ;;
	audiobooks-playing) A=audiobooks E="CYBERSLATE_AB_NOW=1" ;;
	audiobook-back) A=audiobooks+audiobook E="CYBERSLATE_AB_RET=300" ;;
	audiobook-wayback) A=audiobooks+audiobook E="CYBERSLATE_AB_RET=300 CYBERSLATE_AB_KEPT=1" ;;   # (a Journal bookmark's way back: the pill)
	podcasts-bookmarks) A=podcasts E="CYBERSLATE_POD_TAB=2" ;;   # (every episode's bookmarks: one here, one a clip, one from before)
	audiobook-add) A=audiobooks+audiobook_add E="CYBERSLATE_AB_ADD_DEMO=1" ;;
	audiobook-add-own) A=audiobooks+audiobook_add E="CYBERSLATE_AB_ADD_DEMO=1 CYBERSLATE_AB_ADD_OWN=1" ;;   # (+ › Over the Kindle's own network: its made-up name and password)
	audiobook-doze) A=audiobooks+audiobook+podcast_sleep E="CYBERSLATE_DOZE_PLAYING=1" ;;
	podcasts-shows) A=podcasts E="CYBERSLATE_POD_TAB=1" ;;
	podcasts-playing) A=podcasts E="CYBERSLATE_POD_NOW=1" ;;
	podcast-search) A=podcasts+podcast_search E="CYBERSLATE_POD_SEARCH=tide" ;;
	podcast-doze) A=podcasts+audiobook+podcast_sleep E="CYBERSLATE_POD_NOW=1 CYBERSLATE_DOZE_PLAYING=1" ;;
	podcast-nocontents) A=podcasts+audiobook E="CYBERSLATE_AB_CPOP=1" ;;   # (no chapters, no bookmarks: Contents struck, its popover)
	ssh-share-key) A=ssh+ssh_share E="CYBERSLATE_SSH_SHARE_DEMO=1" ;;   # (a made-up key: the screen with one)
	ssh-share-qr) A=ssh+ssh_share E="CYBERSLATE_SSH_SHARE_DEMO=2" ;;    # (… its QR code shown)
	bookmark-card-delete) A=podcasts+audiobook+player_mark+confirm ;;   # (the popup delete confirmation card)
	ssh-share-forget) A=ssh+ssh_share+ssh_forget E="CYBERSLATE_SSH_SHARE_DEMO=1" ;;   # (Forget's warning card)
	vibecode-new) A=vibecode+vibecode_new E="CYBERSLATE_VIBE_SHOT=T-20261112-083000.png" ;;   # (a new ticket, its screenshot)
	vibecode-new-shot) A=vibecode+vibecode_new E="CYBERSLATE_VIBE_SHOT=T-20261112-083000.png CYBERSLATE_VIBE_VIEW=1" ;;   # (… shown whole)
	bitchat-demo) A=bitchat E="CYBERSLATE_BC_DEMO=1" ;;
	bitchat-dm) A=bitchat+bitchat_dm E="CYBERSLATE_BC_DEMO=1" ;;
	bitchat-wipe) A=bitchat E="CYBERSLATE_BC_DEMO=1 CYBERSLATE_BC_WIPE=1" ;;
	esac
}

# the Kindle's tools, faked
mkdir -p "$W/bin" "$W/dir" "$W/home0/logs" "$W/used"
cat > "$W/bin/lipc-get-prop" <<'EOF'
#!/bin/sh
case "$*" in
	*cmState*) echo CONNECTED ;; *wirelessEnable*) echo 1 ;; *battLevel*) echo 72 ;; *isCharging*) echo 0 ;;
	*flMaxIntensity*) echo 24 ;; *flIntensity*) echo 12 ;; *currentAmberLevel*) echo ${SHOT_AMBER:-} ;; *signalStrength*) echo 4/5 ;; *BTstate*) echo ${SHOT_BT:-0} ;;
	*"powerd state"*) echo active ;; *preventScreenSaver*) echo 0 ;; *) echo ;;
esac
EOF
cat > "$W/bin/lipc-hash-prop" <<'FAKE'
#!/bin/sh
cat > /dev/null
case "$*" in
*profileData*) n=0; for e in "1 Harbour Home" "3 Ferry Cafe" "4 Pocket Hotspot" "7 Lighthouse Guest"; do
	printf 'Hash Index: %d\n\tnetid = (%s)\n\tessid = "%s"\n\tsecured = "yes"\n\tkey_mgmt = "WPA2-PSK"\n\tpsk = "not-a-real-password"\n\n' $n "${e%% *}" "${e#* }"; n=$((n + 1)); done ;;
*scanList*) n=0; for e in "5:Harbour Home:yes" "4:Pocket Hotspot:yes" "3:Pier Four Printer:no" "2:Neighbours 5G:no" "1:Ferry Cafe:yes"; do
	printf 'Hash Index: %d\n\tessid = "%s"\n\tsecured = "yes"\n\tknown = "%s"\n\tsignal = (%s)\n\tkey_mgmt = "%s"\n\n' $n "$(echo "$e" | cut -d: -f2)" "${e##*:}" "${e%%:*}" "$([ "${e%%:*}" = 2 ] && echo SAE || echo 'WPA2 PSK')"; n=$((n + 1)); done ;;
*currentEssid*) printf 'Hash Index: 0\n\tnetid = (1)\n\tessid = "Harbour Home"\n\tconnected = "yes"\n' ;;
esac
FAKE
for t in lipc-set-prop lipc-send-event lipc-wait-event iptables wpa_cli sqlite3; do printf '#!/bin/sh\nexit 0\n' > "$W/bin/$t"; done
for t in curl wget; do printf '#!/bin/sh\nexit 7\n' > "$W/bin/$t"; done   # (no network: what needs it shows its offline state)
printf '#!/bin/sh\n[ -f "$WNKIT_RUN/status" ]\n' > "$W/bin/wnkit.sh"   # (White Noise "starts" if the seed has wnkit's files)
chmod +x "$W/bin/"*
ln -s "$ROOT/device/fonts" "$W/dir/fonts"
ln -s "$ROOT/device/dict" "$W/dir/dict"
ln -s "$ROOT/device/skills" "$W/dir/skills"
ln -s "$ROOT/device/icons" "$W/dir/icons"
ln -s "$ROOT/device/pictures" "$W/dir/pictures"
ln -s "$ROOT/device/pages" "$W/dir/pages"
ln -s "$ROOT/py" "$W/dir/py"   # (the Python apps' SDK and runner)
ln -s "$ROOT/pyapps" "$W/dir/pyapps"   # (the core Python apps: Journal, Calendar)
ln -s "$ROOT/vibe" "$W/dir/vibe"       # (the vibe-coded ones: Quizme, Bitcoin, Eyeball)
ln -s "$ROOT/examples" "$W/dir/examples"
mkdir -p "$W/dir/bin"   # (no helpers: cyberslate-tts, -play, -bitchat aren't built for the Mac)

# a battery (status.c's slot reads sysfs): 72 %, not charging
mkdir -p "$W/batt" && echo 72 > "$W/batt/capacity" && echo Discharging > "$W/batt/status"
export CYBERSLATE_BATT="$W/batt"
export PATH="$W/bin:$PATH" CYBERSLATE_DIR="$W/dir" CYBERSLATE_HOME="$H" \
	CYBERSLATE_BOOKS="$H/media/books" AUDIOBOOKS_DIR="$H/media/audiobooks" PODCASTS_DIR="$H/media/podcasts" \
	WNKIT_RUN="$H/wnkit" WNKIT_SH="$W/bin/wnkit.sh" WNKIT_HOLD="$W/wnkit.hold" WNKIT_DATA="$H/wnkit-data" \
	CYBERSLATE_SECRETS="$W/secrets" CYBERSLATE_SCREEN=1072x1448@300 CYBERSLATE_PREVIEW=1 CYBERSLATE_STORAGE_TEST=1 \
	SHOT_NOW="${SHOT_NOW:-1794508200}" TZ="PST8PDT,M3.2.0,M11.1.0"

# The home every screen starts from ($W/home0, copied to $H before each one, so no screen sees what another left
# there): the seed, with @HOME@ in its text files made the home's path and every file's time fixed: 09:00 on the
# fixed day (MTIME in tools/shots-seed-gen.py), or what the seed's MTIMES says (the Reader's and Audiobooks' indexes,
# the library's order, the Bot's filing and Papers' "updated" go by file times)
SEED=${SEED:-$ROOT/tools/shots-seed}
if [ -d "$SEED" ]; then
	cp -R "$SEED"/. "$W/home0/"
	grep -rlI '@HOME@' "$W/home0" | while IFS= read -r f; do sed "s|@HOME@|$H|g" "$f" > "$W/sub" && cat "$W/sub" > "$f"; done
	find "$W/home0" -exec touch -t 202611120900 {} +
	[ -f "$W/home0/MTIMES" ] && while read -r t p; do touch -t "$t" "$W/home0/$p"; done < "$W/home0/MTIMES"
fi
BOOK=$(ls "$W/home0/cache/books" 2>/dev/null | grep -v '[^0-9a-f]' | head -1)
if [ -n "$ENVDIR" ]; then   # (--env: the home in place, the variables printed; nothing drawn)
	cp -Rp "$W/home0" "$H"
	env | grep -E '^(PATH|TZ|SHOT_NOW|CYBERSLATE_[A-Z_]*|CYBERSLATE_[A-Z_]*|AUDIOBOOKS_DIR|PODCASTS_DIR|WNKIT_[A-Z_]*)='
	echo "SEED_BOOK=$BOOK"
	exit 0
fi
fail=0 k=0
for n in $LIST; do
	entry "$n"
	f=$OUT/$(echo "$n" | tr ':+' '--').png
	rm -f "$f"
	k=$((k + 1))
	[ -d "$H" ] && mv "$H" "$W/used/$k"   # (the last screen's home: out of the way; gone with $W)
	cp -Rp "$W/home0" "$H"
	case $n in
	sleep-*) set -- sleepscreen "${n#sleep-}" --png "$f" ;;
	*) set -- shot "$A" "$f" "${WAIT_MS:-1500}" ;;
	esac
	if env $E CYBERSLATE_LOG="$H/logs/shot.txt" "$BIN" "$@" > "$W/out.txt" 2>&1 && [ -s "$f" ]; then :
	else echo "FAILED $n: $(tail -2 "$W/out.txt" | tr '\n' ' ')"; fail=$((fail + 1)); fi
done
echo "$(ls "$OUT"/*.png 2>/dev/null | wc -l | tr -d ' ') screens in $OUT, $fail failed"
[ $fail = 0 ]
