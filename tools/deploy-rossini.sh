#!/bin/sh
# deploy-rossini.sh — build and put the CyberSlate's files on a CyberSlate over SSH.
#
#   tools/deploy-rossini.sh [--no-build] [--wait] [--dry] [HOST]      HOST: cyberslate.local (the Basic), oasis.local
#
# 1. Builds (tools/build-rossini.sh $BUILD_DIR, default .build/rossini) unless --no-build.
# 2. Checks the device is a CyberSlate and refuses any other: the Kindle Basic 2024 (/proc/usid G6G3…, MT8110) or the
#    Oasis 3 (/etc/version.txt _stinger_, i.MX7). The Oasis gets no rossini-bt (a keyboard's Connect: the Basic's ACE
#    HID host, which the Oasis's BSA stack hasn't; the app offers keyboards only where it is). rossini-bitchat goes to
#    both (ACE on the Basic, Broadcom's BSA on the Oasis).
# 3. Compares every file of the manifest (below) with the device by md5; only what differs is sent, as one tar
#    stream into /mnt/us/rossini/.deploy/, and checked there.
# 4. The swap runs on the Kindle, detached (it survives this SSH session): files that need no restart (fonts, icons,
#    skills, the sync scripts) move into place at once. If a binary or launch.sh changed: it closes our app (TERM, 8 s,
#    KILL: the app saves its place and its player stops), keeps each old file as FILE.prev, moves the new ones in,
#    `restart rossini-watch`, and opens again what was in front (the app, and its player if that was on top:
#    /tmp/rossini-front, /tmp/rossini-screen), else Apps. Audio that was playing resumes after the restart:
#    rossini-play / rossini-tts / rossini-noise using CPU just before the swap = playing; the app is then started with
#    ROSSINI_RESUME_PLAY=1 and opens the last played (Podcasts, Audiobooks, Read Along) in its player, playing from
#    its place after a few seconds' gap. Pink Noise isn't a "last played": it opens paused. --wait: wait for audio to
#    stop before swapping (--now is accepted as a no-op).
# 5. /mnt/us/rossini/VERSION says what is there (commit, dirty or not, the binary's md5); logs/deploy.txt has a line.
#
# A vibe-coded app changed on the Kindle is left alone: rossini/vibe/ID/ belongs to the device's Vibe code agent. The
# Kindle records what each shipped file was when last sent (rossini/vibe/.shipped: "MD5 PATH" lines); a file whose md5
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
	-*) echo "usage: tools/deploy-rossini.sh [--no-build] [--wait] [--dry] [HOST]" >&2; exit 1 ;;
	*) HOST=$a ;;
	esac
done
K() { "$ROOT/tools/kssh" "$HOST" -o ConnectTimeout=10 -o BatchMode=yes "$@"; }

manifest() {
	for f in rossini rossini-tts rossini-play rossini-noise rossini-tone rossini-bt rossini-bitchat; do echo "bin/$f rossini/bin/$f r"; done
	for f in rossini-mic rossini-call rossini-duplex rossini-hfp.so rossini-kaf rossini-powerd rossini-netd rossini-btd; do echo "bin/$f rossini/bin/$f p"; done
	[ -f bin/rossini_sco.ko ] && echo "bin/rossini_sco.ko rossini/bin/rossini_sco.ko p"
	[ -f bin/hostapd ] && echo "bin/hostapd rossini/bin/hostapd p"
	[ -f bin/rossini-vault ] && echo "bin/rossini-vault rossini/bin/rossini-vault p"
	echo "device/btstack.sh rossini/btstack.sh p"
	echo "device/launch.sh rossini/launch.sh r"
	for f in autostart.sh ourside.sh dhcp.sh netd-migrate.sh cmds.sh bt-keyboard.sh storytime-sync.sh hostnet.sh transcribe.sh; do echo "device/$f rossini/$f p"; done
	for f in device/icons/*.png; do case "$f" in */ssh.png) ;; *) echo "$f rossini/icons/${f##*/} p" ;; esac; done
	for f in device/fonts/*; do echo "$f rossini/fonts/${f##*/} p"; done
	for f in device/dict/en.txt device/dict/LICENSE.txt; do echo "$f rossini/dict/${f##*/} p"; done
	for f in device/skills/*.md; do echo "$f rossini/skills/${f##*/} p"; done
	echo "device/sshd/sshd.sh sshd/sshd.sh p"
	[ -f bin/sshd/kmdns ] && echo "bin/sshd/kmdns sshd/kmdns p"
	echo "device/whitenoise/wnkit.sh whitenoise/wnkit.sh p"
	for f in device/pictures/*.png; do [ -f "$f" ] && echo "$f rossini/pictures/${f##*/} p"; done
	for f in device/pages/*.html; do [ -f "$f" ] && echo "$f rossini/pages/${f##*/} p"; done
	for f in py/*.py py/skills/*/SKILL.md pyapps/*/*.py pyapps/*/app.json vibe/*/*.py vibe/*/app.json \
		vibe/*/*.svg pyapps/*/*.svg pyapps/*/*.md pyapps/*/skills/*/SKILL.md \
		examples/*/*.py examples/*/app.json examples/*/*.svg examples/*/shot.png; do
		[ -f "$f" ] && echo "$f rossini/$f p"
	done
	for f in pyapps/*/assets/*.jpg pyapps/*/assets/*.png pyapps/*/assets/tours/*/*; do [ -f "$f" ] && echo "$f rossini/$f p"; done
	for f in pyapps/*/lessons/*.py pyapps/*/lessons/*.json; do [ -f "$f" ] && echo "$f rossini/$f p"; done   # (Math's lessons and cards)
	for f in pyapps/*/artifacts/*.json; do [ -f "$f" ] && echo "$f rossini/$f p"; done   # (the Academy's artifacts)
	[ -f bin/rossini-texd ] && echo "bin/rossini-texd rossini/pyapps/math/texd p"   # (TeX for Math: in its own folder, which its jail sees)
	[ -f bin/rossini-texd ] && echo "bin/rossini-texd rossini/pyapps/academy/texd p"  # (TeX + scene.py diagrams for Academy)
	[ -f bin/rossini-texd ] && echo "bin/rossini-texd rossini/pyapps/logic/texd p"  # (TeX for Logic's board: its explanations and lessons)
	for f in device/migrations/*.sh; do [ -f "$f" ] && echo "$f rossini/migrations/${f##*/} r"; done
}

if [ $BUILD = 1 ]; then
	B=${BUILD_DIR:-$ROOT/.build/rossini}
	echo "building ($B)…"
	"$ROOT/tools/build-rossini.sh" "$B" > "$B.deploy-build.log" 2>&1 || { tail -20 "$B.deploy-build.log"; echo "build failed" >&2; exit 1; }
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
echo rossini/vibe/.shipped >> "$W/dests"
K 'echo "usid $(cut -c1-4 /proc/usid 2>/dev/null) $(grep -c "MT8110" /proc/cpuinfo) $(grep -c "_stinger_" /etc/version.txt) $(grep -c "i.MX7" /proc/cpuinfo)"; cd /mnt/us && while read -r f; do [ -f "$f" ] && echo "$(md5sum < "$f" | cut -c1-32) $f"; done; sed "s/^/shipped /" rossini/vibe/.shipped 2>/dev/null; true' < "$W/dests" > "$W/remote" ||
	{ echo "can't reach $HOST over SSH (is SSH on? Apps › the status panel › SSH)" >&2; exit 1; }
if grep -q '^usid G6G3 [1-9]' "$W/remote"; then MODEL=basic
elif grep -q '^usid [^ ]* 0 [1-9] [1-9]' "$W/remote"; then MODEL=oasis
else echo "$HOST is not a CyberSlate, the Kindle Basic 2024 or the Oasis 3 ($(head -1 "$W/remote")): nothing sent" >&2; exit 1; fi
if [ $MODEL = oasis ]; then   # (no ACE Bluetooth there: the helpers stay off it)
	grep -v -e ' rossini/bin/rossini-bt ' -e ' rossini/bin/rossini-mic ' -e ' rossini/bin/rossini-call ' -e ' rossini/bin/rossini-duplex ' -e ' rossini/bin/rossini-hfp.so ' -e ' rossini/bin/rossini_sco.ko ' \
		-e ' rossini/bin/rossini-btd ' -e ' rossini/btstack.sh ' "$W/local" > "$W/local.m"; mv "$W/local.m" "$W/local"
fi
echo "$HOST: the $( [ $MODEL = basic ] && echo "Kindle Basic 2024" || echo "Oasis 3")"

# the vibe-coded apps' files: one the Kindle has changed since it was shipped stays as it is there; .shipped (what each
# was when last sent) is made anew and goes with the rest
: > "$W/shipped"
: > "$W/left"
while read -r sum dst cls src; do
	case "$dst" in rossini/vibe/*) ;; *) echo "$sum $dst $cls $src" >> "$W/local.n"; continue ;; esac
	was=$(grep "^shipped [0-9a-f]* $dst\$" "$W/remote" | cut -d' ' -f2)
	has=$(grep "^[0-9a-f]* $dst\$" "$W/remote" | cut -d' ' -f1)
	if [ -n "$was" ] && [ -n "$has" ] && [ "$has" != "$was" ]; then
		echo "$dst" >> "$W/left"; echo "$was $dst" >> "$W/shipped"
	else
		echo "$sum $dst $cls $src" >> "$W/local.n"; echo "$sum $dst" >> "$W/shipped"
	fi
done < "$W/local"
echo "$(md5 -q "$W/shipped" 2>/dev/null || md5sum < "$W/shipped" | cut -c1-32) rossini/vibe/.shipped p $W/shipped" >> "$W/local.n"
mv "$W/local.n" "$W/local"
[ -s "$W/left" ] && { echo "left as they are (changed on this Kindle since they were shipped):"; sed 's/^/  /' "$W/left"; }

: > "$W/changed"
while read -r sum dst cls src; do
	grep -q "^$sum $dst\$" "$W/remote" || echo "$dst $cls $src" >> "$W/changed"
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
MD5_BIN=$(md5 -q bin/rossini 2>/dev/null || md5sum < bin/rossini | cut -c1-8)
echo "$REV $(date '+%F %T') rossini $(printf '%s' "$MD5_BIN" | cut -c1-8)" > "$W/stage/VERSION"

cat > "$W/stage/swap.sh" <<'EOF'
#!/bin/sh
# (tools/deploy-rossini.sh's swap, on the Kindle: see that file) swap.sh NOW RESTART
NOW=$1 RESTART=$2
D=/mnt/us/rossini S=/mnt/us/rossini/.deploy L=/mnt/us/rossini/logs/deploy.txt ST=/tmp/rossini-deploy.status
say() { echo "$(date '+%F %T') deploy: $*" >> $L; echo "$*" > $ST; }
ticks() {   # active audio players, voice calls, and recordings' CPU ticks so far
	t=0
	for p in $(pidof rossini-play rossini-tts rossini-noise rossini-call rossini-mic 2>/dev/null); do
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
WAS=   # audio playing as the app closes: it plays again after (the app's ROSSINI_RESUME_PLAY)
[ "$RESTART" = 1 ] && [ "$NOW" = 1 ] && playing && WAS=1
touch $S   # (ourside.sh's guard stands back while the stage is fresh: deploy_swapping)
A=$(cat /tmp/rossini-app.pid 2>/dev/null); up=
F=$(cat /tmp/rossini-front 2>/dev/null); SC=$(cat /tmp/rossini-screen 2>/dev/null)   # (what was in front: opened again after)
if [ "$RESTART" = 1 ] && [ -n "$A" ] && kill -0 "$A" 2>/dev/null && tr '\0' ' ' < /proc/$A/cmdline | grep -q 'bin/rossini '; then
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
if grep -q '^rossini/bin/rossini-powerd ' $S/MANIFEST 2>/dev/null && [ -S /var/run/rossini-powerd.sock ] && [ -x $D/ourside.sh ]; then
	sh $D/ourside.sh powerd-restart >> $L 2>&1
fi
if grep -q '^rossini/bin/rossini-netd ' $S/MANIFEST 2>/dev/null && [ -S /var/run/rossini-netd.sock ] && [ -x $D/ourside.sh ]; then
	sh $D/ourside.sh netd-restart >> $L 2>&1
fi
if grep -q '^rossini/bin/rossini-btd ' $S/MANIFEST 2>/dev/null && [ -S /var/run/rossini-btd.sock ] && [ -x $D/ourside.sh ]; then
	sh $D/ourside.sh btd-restart >> $L 2>&1
fi
if grep -q '^rossini/ourside.sh ' $S/MANIFEST 2>/dev/null && kill -0 "$(cat /tmp/rossini-guard.pid 2>/dev/null)" 2>/dev/null; then
	setsid sh $D/ourside.sh guard < /dev/null >> $D/logs/ourside.txt 2>&1 &   # (a running guard keeps the script it began with)
fi
if grep -q '^sshd/kmdns ' $S/MANIFEST 2>/dev/null && [ -f /var/run/kmdns.pid ] && [ -x $D/dhcp.sh ]; then
	sh $D/dhcp.sh kmdns >> $L 2>&1 || true
fi
if [ "$RESTART" = 1 ]; then
	if initctl status lab126_gui 2>/dev/null | grep -q stop/ && [ -x $D/ourside.sh ]; then
		sh $D/ourside.sh watch-restart >> $L 2>&1
	elif [ -f /etc/upstart/rossini-watch.conf ]; then restart rossini-watch > /dev/null 2>&1 || start rossini-watch > /dev/null 2>&1
	else W=$(cat /tmp/rossini-watch.pid 2>/dev/null); [ -n "$W" ] && kill "$W" 2>/dev/null; fi
	sleep 2
	if [ -n "$up" ] && [ -n "$F" ] && [ "$F" != apps ] && [ "$F" != kindle ] && $D/bin/rossini has "$F"; then
		ROSSINI_RESUME="$SC" ROSSINI_RESUME_PLAY=$WAS sh $D/launch.sh "$F"   # (the app that was in front, its player if that was up: cyberslate.c)
	elif [ -n "$up" ]; then ROSSINI_RESUME_PLAY=$WAS sh $D/launch.sh apps checked; fi
	sleep 4
fi
N=$(cat /tmp/rossini-app.pid 2>/dev/null)
say "done: $(cat $D/VERSION); $(wc -l < $S/MANIFEST) files${up:+; the app closed and opened again at ${F:-apps}${SC:+ ($SC)} (pid $N)${WAS:+, what was playing started again}}"
rm -rf $S
EOF

COPYFILE_DISABLE=1 tar cf - -C "$W/stage" . | K 'rm -rf /mnt/us/rossini/.deploy && mkdir -p /mnt/us/rossini/.deploy /mnt/us/rossini/logs && tar xf - -C /mnt/us/rossini/.deploy && rm -f /tmp/rossini-deploy.status'
# what arrived is what was sent
K 'cd /mnt/us/rossini/.deploy && while read -r f cls; do echo "$(md5sum < "$f" | cut -c1-32) $f"; done < MANIFEST' > "$W/staged"
while read -r dst cls src; do
	sum=$(grep " $dst " "$W/local" | cut -d' ' -f1)
	grep -q "^$sum $dst\$" "$W/staged" || { echo "$dst arrived damaged: nothing swapped (the stage is /mnt/us/rossini/.deploy)" >&2; exit 1; }
done < "$W/changed"

K "setsid sh /mnt/us/rossini/.deploy/swap.sh $NOW $RESTART > /dev/null 2>&1 < /dev/null &"
echo "staged $(wc -l < "$W/changed" | tr -d ' ') files; swapping…"
i=0
while [ $i -lt 30 ]; do
	sleep 2
	s=$(K 'cat /tmp/rossini-deploy.status 2>/dev/null' 2>/dev/null || true)
	case "$s" in
	done:*) echo "$s"; exit 0 ;;
	FAILED*) echo "$s" >&2; exit 1 ;;
	waiting:*) echo "$s"; echo "staged, not swapped yet: it swaps by itself (logs/deploy.txt), or run again with --now"; exit 3 ;;
	esac
	i=$((i + 1))
done
echo "no word from the swap after 60 s: see /mnt/us/rossini/logs/deploy.txt" >&2
exit 1
