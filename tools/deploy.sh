#!/bin/sh
# deploy.sh — build and put the CyberSlate's files on a CyberSlate over SSH.
#
#   tools/deploy.sh [--no-build] [--wait] [--dry] [HOST]      HOST: cyberslate.local (the Basic), oasis.local
#
# 1. Builds (tools/build.sh $BUILD_DIR, default .build/cyberslate) unless --no-build.
# 2. Checks the device is a CyberSlate and refuses any other: the Kindle Basic 2024 (/proc/usid G6G3…, MT8110) or the
#    Oasis 3 (/etc/version.txt _stinger_, i.MX7). The Oasis gets no cyberslate-bt (a keyboard's Connect: the Basic's ACE
#    HID host, which the Oasis's BSA stack hasn't; the app offers keyboards only where it is). cyberslate-bitchat goes to
#    both (ACE on the Basic, Broadcom's BSA on the Oasis).
# 3. Compares every file of the manifest (below) with the device by md5; only what differs is sent, as one tar
#    stream into /mnt/us/cyberslate/.deploy/, and checked there.
# 4. The swap runs on the Kindle, detached (it survives this SSH session): files that need no restart (fonts, icons,
#    skills, the sync scripts) move into place at once. If a binary or launch.sh changed: it closes our app (TERM, 8 s,
#    KILL: the app saves its place and its player stops), keeps each old file as FILE.prev, moves the new ones in,
#    `restart cyberslate-watch`, and opens again what was in front (the app, and its player if that was on top:
#    /tmp/cyberslate/front, /tmp/cyberslate/screen), else Apps. Audio that was playing resumes after the restart:
#    cyberslate-play / cyberslate-tts / cyberslate-noise using CPU just before the swap = playing; the app is then started with
#    CYBERSLATE_RESUME_PLAY=1 and opens the last played (Podcasts, Audiobooks, Read Along) in its player, playing from
#    its place after a few seconds' gap. Pink Noise isn't a "last played": it opens paused. --wait: wait for audio to
#    stop before swapping (--now is accepted as a no-op).
# 5. /mnt/us/cyberslate/VERSION says what is there (commit, dirty or not, the binary's md5); logs/deploy.txt has a line.
#
# A vibe-coded app changed on the Kindle is left alone: cyberslate/vibe/ID/ belongs to the device's Vibe code agent. The
# Kindle records what each shipped file was when last sent (cyberslate/vibe/.shipped: "MD5 PATH" lines); a file whose md5
# differs on the Kindle is skipped ("left: changed on this Kindle"). Nothing on the Kindle is ever deleted by a deploy,
# so an app made there stays.
#
# --dry: stop after step 3's list (nothing sent). Exit: 0 deployed or nothing to do, 3 staged and waiting for the
# audio to stop (--wait only: it swaps by itself; logs/deploy.txt), 1 failed.
# The manifest: "SOURCE DEST CLASS", DEST under /mnt/us, CLASS r = the app restarts for it, p = plain.
# Not here (built or made by hand, rarely): sshd/{pwrkey,dropbearmulti,authorized_keys}, whitenoise/bin/wnkit,
# fonts/clock.ttf (device only), the Library's scriptlets (pinned: README).
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
BUILD=1 NOW=1 DRY=0
HOST=${CYBERSLATE_HOST:-}
[ -z "$HOST" ] && [ -s "$ROOT/ssh/host" ] && HOST=$(cat "$ROOT/ssh/host")
[ -z "$HOST" ] && HOST=cyberslate.local
for a in "$@"; do
	case "$a" in
	--no-build) BUILD=0 ;; --now) NOW=1 ;; --wait) NOW=0 ;; --dry) DRY=1 ;;
	-*) echo "usage: tools/deploy.sh [--no-build] [--wait] [--dry] [HOST]" >&2; exit 1 ;;
	*) HOST=$a ;;
	esac
done
K() { "$ROOT/tools/kssh" "$HOST" -o ConnectTimeout=10 -o BatchMode=yes "$@"; }

manifest() {
	for f in cyberslate cyberslate-tts cyberslate-play cyberslate-noise cyberslate-tone cyberslate-bt cyberslate-bitchat; do echo "bin/$f cyberslate/bin/$f r"; done
	for f in cyberslate-mic cyberslate-call cyberslate-duplex cyberslate-hfp.so cyberslate-kaf cyberslate-powerd cyberslate-netd cyberslate-btd; do echo "bin/$f cyberslate/bin/$f p"; done
	[ -f bin/rossini_sco.ko ] && echo "bin/rossini_sco.ko cyberslate/bin/rossini_sco.ko p"
	[ -f bin/hostapd ] && echo "bin/hostapd cyberslate/bin/hostapd p"
	[ -f bin/cyberslate-vault ] && echo "bin/cyberslate-vault cyberslate/bin/cyberslate-vault p"
	echo "device/btstack.sh cyberslate/btstack.sh p"
	echo "device/launch.sh cyberslate/launch.sh r"
	for f in autostart.sh startup.sh dhcp.sh netd-migrate.sh cmds.sh bt-keyboard.sh storytime-sync.sh hostnet.sh transcribe.sh; do echo "device/$f cyberslate/$f p"; done
	for f in device/icons/*.png; do case "$f" in */ssh.png) ;; *) echo "$f cyberslate/icons/${f##*/} p" ;; esac; done
	for f in device/fonts/*; do echo "$f cyberslate/fonts/${f##*/} p"; done
	for f in device/dict/en.txt device/dict/LICENSE.txt; do echo "$f cyberslate/dict/${f##*/} p"; done
	echo "device/sshd/sshd.sh sshd/sshd.sh p"
	[ -f bin/sshd/kmdns ] && echo "bin/sshd/kmdns sshd/kmdns p"
	echo "device/whitenoise/wnkit.sh whitenoise/wnkit.sh p"
	for f in device/pictures/*.png; do [ -f "$f" ] && echo "$f cyberslate/pictures/${f##*/} p"; done
	for f in device/spoken/*.wav; do [ -f "$f" ] && echo "$f cyberslate/spoken/${f##*/} p"; done   # (what the slate says by itself: tools/voice-clips.py)
	for f in device/pages/*.html; do [ -f "$f" ] && echo "$f cyberslate/pages/${f##*/} p"; done
	for f in py/*.py pyapps/*/*.py pyapps/*/app.json vibe/*/*.py vibe/*/app.json \
		vibe/*/*.svg pyapps/*/*.svg pyapps/*/*.md pyapps/*/modes/*.md pyapps/*/skills/*/SKILL.md \
		examples/*/*.py examples/*/app.json examples/*/*.svg examples/*/shot.png; do
		[ -f "$f" ] && echo "$f cyberslate/$f p"
	done
	for f in pyapps/*/assets/*.jpg pyapps/*/assets/*.png pyapps/*/assets/tours/*/*; do [ -f "$f" ] && echo "$f cyberslate/$f p"; done
	for f in pyapps/*/lessons/*.py pyapps/*/lessons/*.json; do [ -f "$f" ] && echo "$f cyberslate/$f p"; done   # (Math's lessons and cards)
	for f in pyapps/*/artifacts/*.json; do [ -f "$f" ] && echo "$f cyberslate/$f p"; done   # (the Academy's artifacts)
	[ -f bin/cyberslate-texd ] && echo "bin/cyberslate-texd cyberslate/pyapps/math/texd p"   # (TeX for Math: in its own folder, which its jail sees)
	[ -f bin/cyberslate-texd ] && echo "bin/cyberslate-texd cyberslate/pyapps/academy/texd p"  # (TeX + scene.py diagrams for Academy)
	[ -f bin/cyberslate-texd ] && echo "bin/cyberslate-texd cyberslate/pyapps/logic/texd p"  # (TeX for Logic's board: its explanations and lessons)
	for f in device/migrations/*.sh; do [ -f "$f" ] && echo "$f cyberslate/migrations/${f##*/} r"; done
}

if [ $BUILD = 1 ]; then
	B=${BUILD_DIR:-$ROOT/.build/cyberslate}
	echo "building ($B)…"
	"$ROOT/tools/build.sh" "$B" > "$B.deploy-build.log" 2>&1 || { tail -20 "$B.deploy-build.log"; echo "build failed" >&2; exit 1; }
	n=$(grep -c 'warning:' "$B.deploy-build.log" || true)
	[ "$n" = 0 ] || echo "build: $n warnings ($B.deploy-build.log)"
fi

W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
manifest > "$W/manifest"
while read -r src dst cls; do
	[ -f "$src" ] || { echo "missing: $src (build first?)" >&2; exit 1; }
	echo "$(md5 -q "$src" 2>/dev/null || md5sum < "$src" | cut -c1-32) $dst $cls $src"
done < "$W/manifest" > "$W/local"

# the device: is it the Basic, and what does it have
cut -d' ' -f2 "$W/local" > "$W/dests"
echo cyberslate/vibe/.shipped >> "$W/dests"
K 'echo "usid $(cut -c1-4 /proc/usid 2>/dev/null) $(grep -c "MT8110" /proc/cpuinfo) $(grep -c "_stinger_" /etc/version.txt) $(grep -c "i.MX7" /proc/cpuinfo)"; cd /mnt/us && while read -r f; do [ -f "$f" ] && echo "$(md5sum < "$f" | cut -c1-32) $f"; done; sed "s/^/shipped /" cyberslate/vibe/.shipped 2>/dev/null; true' < "$W/dests" > "$W/remote" ||
	{ echo "can't reach $HOST over SSH (is SSH on? Apps › the status panel › SSH)" >&2; exit 1; }
if grep -q '^usid G6G3 [1-9]' "$W/remote"; then MODEL=basic
elif grep -q '^usid [^ ]* 0 [1-9] [1-9]' "$W/remote"; then MODEL=oasis
else echo "$HOST is not a CyberSlate, the Kindle Basic 2024 or the Oasis 3 ($(head -1 "$W/remote")): nothing sent" >&2; exit 1; fi
if [ $MODEL = oasis ]; then   # (no ACE Bluetooth there: the helpers stay off it)
	grep -v -e ' cyberslate/bin/cyberslate-bt ' -e ' cyberslate/bin/cyberslate-mic ' -e ' cyberslate/bin/cyberslate-call ' -e ' cyberslate/bin/cyberslate-duplex ' -e ' cyberslate/bin/cyberslate-hfp.so ' -e ' cyberslate/bin/rossini_sco.ko ' \
		-e ' cyberslate/bin/cyberslate-btd ' -e ' cyberslate/btstack.sh ' "$W/local" > "$W/local.m"; mv "$W/local.m" "$W/local"
fi
echo "$HOST: the $( [ $MODEL = basic ] && echo "Kindle Basic 2024" || echo "Oasis 3")"

# the vibe-coded apps' files: one the Kindle has changed since it was shipped (or created locally with no ledger line)
# stays as it is there; .shipped (what each was when last sent) is made anew and goes with the rest
: > "$W/shipped"
: > "$W/left"
while read -r sum dst cls src; do
	case "$dst" in cyberslate/vibe/*) ;; *) echo "$sum $dst $cls $src" >> "$W/local.n"; continue ;; esac
	was=$(awk -v p="$dst" '$1=="shipped" && $3==p {print $2; exit}' "$W/remote")
	has=$(awk -v p="$dst" '$1!="shipped" && $2==p {print $1; exit}' "$W/remote")
	if [ -n "$has" ] && { [ -z "$was" ] || [ "$has" != "$was" ]; }; then
		echo "$dst" >> "$W/left"
		[ -n "$was" ] && echo "$was $dst" >> "$W/shipped"
	else
		echo "$sum $dst $cls $src" >> "$W/local.n"; echo "$sum $dst" >> "$W/shipped"
	fi
done < "$W/local"
echo "$(md5 -q "$W/shipped" 2>/dev/null || md5sum < "$W/shipped" | cut -c1-32) cyberslate/vibe/.shipped p $W/shipped" >> "$W/local.n"
mv "$W/local.n" "$W/local"
[ -s "$W/left" ] && { echo "left as they are (created or changed on this Kindle):"; sed 's/^/  /' "$W/left"; }

: > "$W/changed"
while read -r sum dst cls src; do
	grep -Fqx "$sum $dst" "$W/remote" || echo "$dst $cls $src" >> "$W/changed"
done < "$W/local"
if [ ! -s "$W/changed" ]; then
	echo "nothing to do: the Kindle has all $(wc -l < "$W/local" | tr -d ' ') files as they are here"
	exit 0
fi
echo "to send:"
sed 's/^/  /' "$W/changed" | cut -d' ' -f1-4
[ $DRY = 1 ] && exit 0

# stage: one tar stream, the files at their paths under /mnt/us
mkdir -p "$W/stage"
RESTART=0
while read -r dst cls src; do
	mkdir -p "$W/stage/$(dirname "$dst")"
	cp "$src" "$W/stage/$dst"
	echo "$dst $cls" >> "$W/stage/MANIFEST"
	[ "$cls" = r ] && RESTART=1
done < "$W/changed"
REV=$(git rev-parse --short HEAD 2>/dev/null || echo "?")
[ -n "$(git status --porcelain -- src py pyapps vibe examples device 2>/dev/null)" ] && REV="$REV+dirty"
MD5_BIN=$(md5 -q bin/cyberslate 2>/dev/null || md5sum < bin/cyberslate | cut -c1-8)
echo "$REV $(date '+%F %T') cyberslate $(printf '%s' "$MD5_BIN" | cut -c1-8)" > "$W/stage/VERSION"

cat > "$W/stage/swap.sh" <<'EOF'
#!/bin/sh
# (tools/deploy.sh's swap, on the Kindle: see that file) swap.sh NOW RESTART
NOW=$1 RESTART=$2
D=/mnt/us/cyberslate S=/mnt/us/cyberslate/.deploy L=/mnt/us/cyberslate/logs/deploy.txt ST=/tmp/cyberslate/deploy.status
mkdir -p -m 1777 /tmp/cyberslate 2>/dev/null || true
say() { echo "$(date '+%F %T') deploy: $*" >> $L; echo "$*" > $ST; }
ticks() {   # active audio players, voice calls, and recordings' CPU ticks so far
	t=0
	for p in $(pidof cyberslate-play cyberslate-tts cyberslate-noise cyberslate-call cyberslate-mic 2>/dev/null); do
		set -- $(sed 's/.*) //' /proc/$p/stat 2>/dev/null)
		t=$((t + ${12:-0} + ${13:-0}))
	done
	echo $t
}
playing() { a=$(ticks); sleep 2; b=$(ticks); [ $((b - a)) -gt 5 ]; }
if [ "$RESTART" = 1 ] && [ "$NOW" != 1 ]; then
	n=0
	while playing; do
		[ $n = 0 ] && say "waiting: audio is playing (the swap comes when it stops)"
		n=$((n + 1)); sleep 5
	done
fi
WAS=   # audio playing as the app closes: it plays again after (the app's CYBERSLATE_RESUME_PLAY)
[ "$RESTART" = 1 ] && [ "$NOW" = 1 ] && playing && WAS=1
touch $S   # (startup.sh's guard stands back while the stage is fresh: deploy_swapping)
A=$(cat /tmp/cyberslate/app.pid 2>/dev/null); up=
F=$(cat /tmp/cyberslate/front 2>/dev/null); SC=$(cat /tmp/cyberslate/screen 2>/dev/null)   # (what was in front: opened again after)
if [ "$RESTART" = 1 ] && [ -n "$A" ] && kill -0 "$A" 2>/dev/null && tr '\0' ' ' < /proc/$A/cmdline | grep -q 'bin/cyberslate '; then
	up=1
	kill "$A"; i=0
	while [ $i -lt 80 ] && kill -0 "$A" 2>/dev/null; do usleep 100000; i=$((i + 1)); done
	kill -0 "$A" 2>/dev/null && { kill -9 "$A"; sleep 1; }
fi
PY_LIST=
while read -r f cls; do
	mkdir -p "/mnt/us/$(dirname "$f")"
	[ "$cls" = r ] && [ -f "/mnt/us/$f" ] && cp -p "/mnt/us/$f" "/mnt/us/$f.prev"
	mv "$S/$f" "/mnt/us/$f" || { say "FAILED at $f"; exit 1; }
	case "$f" in */bin/* | sshd/kmdns | *.sh) chmod 755 "/mnt/us/$f" ;; *.py) PY_LIST="$PY_LIST /mnt/us/$f" ;; esac
done < $S/MANIFEST
if [ -n "$PY_LIST" ]; then   # core pyapps/ and py/ are read-only in app jails, so compile fresh .pyc while root
	PY=
	for p in /mnt/base-us/python3/bin/python3.14 /mnt/us/python3/bin/python3.14; do
		[ -x "$p" ] && { PY=$p; break; }
	done
	[ -n "$PY" ] && "$PY" -m py_compile $PY_LIST >> $L 2>&1 || true
fi
mv $S/VERSION $D/VERSION
for m in $D/migrations/*.sh; do   # (each once: files moved to where the new version looks for them)
	[ -f "$m" ] || continue
	grep -qx "${m##*/}" $D/migrations/done 2>/dev/null && continue
	echo "$(date '+%F %T') deploy: migration ${m##*/}" >> $L
	if sh "$m" >> $L 2>&1; then echo "${m##*/}" >> $D/migrations/done; else say "FAILED: migration ${m##*/}"; exit 1; fi
done
sync
touch $S
if grep -q '^cyberslate/bin/cyberslate-powerd ' $S/MANIFEST 2>/dev/null && [ -S /var/run/cyberslate/powerd.sock ] && [ -x $D/startup.sh ]; then
	sh $D/startup.sh powerd-restart >> $L 2>&1
fi
if grep -q '^cyberslate/bin/cyberslate-netd ' $S/MANIFEST 2>/dev/null && [ -S /var/run/cyberslate/netd.sock ] && [ -x $D/startup.sh ]; then
	sh $D/startup.sh netd-restart >> $L 2>&1
fi
if grep -q '^cyberslate/bin/cyberslate-btd ' $S/MANIFEST 2>/dev/null && [ -S /var/run/cyberslate/btd.sock ] && [ -x $D/startup.sh ]; then
	sh $D/startup.sh btd-restart >> $L 2>&1
fi
if grep -q '^cyberslate/startup.sh ' $S/MANIFEST 2>/dev/null && kill -0 "$(cat /tmp/cyberslate/guard.pid 2>/dev/null)" 2>/dev/null; then
	setsid sh $D/startup.sh guard < /dev/null >> $D/logs/startup.txt 2>&1 &   # (a running guard keeps the script it began with)
fi
if grep -q '^sshd/kmdns ' $S/MANIFEST 2>/dev/null && [ -f /var/run/kmdns.pid ] && [ -x $D/dhcp.sh ]; then
	sh $D/dhcp.sh kmdns >> $L 2>&1 || true
fi
if [ "$RESTART" = 1 ]; then
	if initctl status lab126_gui 2>/dev/null | grep -q stop/ && [ -x $D/startup.sh ]; then
		sh $D/startup.sh watch-restart >> $L 2>&1
	elif [ -f /etc/upstart/cyberslate-watch.conf ]; then restart cyberslate-watch > /dev/null 2>&1 || start cyberslate-watch > /dev/null 2>&1
	else W=$(cat /tmp/cyberslate/watch.pid 2>/dev/null); [ -n "$W" ] && kill "$W" 2>/dev/null; fi
	sleep 2
	if [ -n "$up" ] && [ -n "$F" ] && [ "$F" != apps ] && [ "$F" != kindle ] && $D/bin/cyberslate has "$F"; then
		CYBERSLATE_RESUME="$SC" CYBERSLATE_RESUME_PLAY=$WAS sh $D/launch.sh "$F"   # (the app that was in front, its player if that was up: cyberslate.c)
	elif [ -n "$up" ]; then CYBERSLATE_RESUME_PLAY=$WAS sh $D/launch.sh apps checked; fi
	sleep 4
fi
N=$(cat /tmp/cyberslate/app.pid 2>/dev/null)
say "done: $(cat $D/VERSION); $(wc -l < $S/MANIFEST) files${up:+; the app closed and opened again at ${F:-apps}${SC:+ ($SC)} (pid $N)${WAS:+, what was playing started again}}"
rm -rf $S
EOF

COPYFILE_DISABLE=1 tar cf - -C "$W/stage" . | K 'rm -rf /mnt/us/cyberslate/.deploy && mkdir -p /mnt/us/cyberslate/.deploy /mnt/us/cyberslate/logs && tar xf - -C /mnt/us/cyberslate/.deploy && rm -f /tmp/cyberslate/deploy.status'
# what arrived is what was sent
K 'cd /mnt/us/cyberslate/.deploy && while read -r f cls; do echo "$(md5sum < "$f" | cut -c1-32) $f"; done < MANIFEST' > "$W/staged"
while read -r dst cls src; do
	sum=$(awk -v p="$dst" '$2==p {print $1; exit}' "$W/local")
	grep -Fqx "$sum $dst" "$W/staged" || { echo "$dst arrived damaged: nothing swapped (the stage is /mnt/us/cyberslate/.deploy)" >&2; exit 1; }
done < "$W/changed"

K "setsid sh /mnt/us/cyberslate/.deploy/swap.sh $NOW $RESTART > /dev/null 2>&1 < /dev/null &"
echo "staged $(wc -l < "$W/changed" | tr -d ' ') files; swapping…"
i=0
while [ $i -lt 30 ]; do
	sleep 2
	s=$(K 'cat /tmp/cyberslate/deploy.status 2>/dev/null' 2>/dev/null || true)
	case "$s" in
	done:*) echo "$s"; exit 0 ;;
	FAILED*) echo "$s" >&2; exit 1 ;;
	waiting:*) echo "$s"; echo "staged, not swapped yet: it swaps by itself (logs/deploy.txt), or run again with --now"; exit 3 ;;
	esac
	i=$((i + 1))
done
echo "no word from the swap after 60 s: see /mnt/us/cyberslate/logs/deploy.txt" >&2
exit 1
