#!/bin/sh
# deploy.sh — build and put the CyberSlate's files on a CyberSlate (Kindle or Kobo) over SSH.
#
#   tools/deploy.sh [--kobo] [--no-build] [--wait] [--dry] [HOST]
#     Kindle HOST: cyberslate.local (the Basic), oasis.local (default: $CYBERSLATE_HOST or ssh/host)
#     Kobo HOST:   192.168.x.y or kobo.local (default: $CYBERSLATE_KOBO_HOST or ssh/kobo_host)
#
# 1. Builds (Kindle: tools/build.sh $BUILD_DIR; Kobo: tools/build.sh --kobo $BUILD_DIR) unless --no-build.
# 2. Checks the device is a CyberSlate and refuses any other: Kindle Basic 2024 (/proc/usid G6G3…, MT8110),
#    Oasis 3 (/etc/version.txt _stinger_, i.MX7), or (with --kobo) Kobo Libra Colour (/mnt/onboard/.kobo/version +
#    /opt/cyberslate).
# 3. Compares every file of the manifest with the device by md5; only what differs is sent, as one tar stream into
#    the device's .deploy/ staging folder, and verified by md5 there.
# 4. The swap runs on the device, detached (survives SSH disconnect): files that need no restart move into place at
#    once; if a binary or launcher changed, it stops our app cleanly (TERM, 8 s, KILL), saves .prev backups, swaps the
#    new files in, compiles changed .py files, restarts any updated daemon, and reopens what was in front (resuming
#    audio if it was playing). --wait: wait for audio to stop before swapping (--now is accepted as a no-op).
# 5. VERSION says what is installed (commit, dirty flag, binary md5); logs/deploy.txt records each deploy.
#
# A vibe-coded app changed on the device is left alone: vibe/ID/ belongs to the device's Vibe code agent. The device
# records what each shipped file was when last sent (vibe/.shipped: "MD5 PATH" lines); any file modified or created on
# the device is skipped ("left as they are"). Nothing on the device is ever deleted by a deploy.
#
# --dry: stop after step 3's list (nothing sent). Exit: 0 deployed or nothing to do, 3 staged and waiting for
# audio to stop (--wait only), 1 failed.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
[ -d /opt/homebrew/bin ] && PATH="$PATH:/opt/homebrew/bin"
KOBO=0 BUILD=1 NOW=1 DRY=0 HOST=""
for a in "$@"; do
	case "$a" in
	--kobo) KOBO=1 ;; --no-build) BUILD=0 ;; --now) NOW=1 ;; --wait) NOW=0 ;; --dry) DRY=1 ;;
	-*) echo "usage: tools/deploy.sh [--kobo] [--no-build] [--wait] [--dry] [HOST]" >&2; exit 1 ;;
	*) HOST=$a ;;
	esac
done
if [ $KOBO = 1 ]; then
	[ -z "$HOST" ] && HOST=${CYBERSLATE_KOBO_HOST:-}
	[ -z "$HOST" ] && [ -s "$ROOT/ssh/kobo_host" ] && HOST=$(cat "$ROOT/ssh/kobo_host")
	[ -z "$HOST" ] && HOST=kobo.local
	K() { "$ROOT/tools/kssh" --kobo "$HOST" -o ConnectTimeout=10 -o BatchMode=yes "$@"; }
	if [ -n "$BUILD_DIR" ]; then B=$BUILD_DIR
	elif [ -d "$ROOT/../.build" ]; then B=$ROOT/../.build/cyberslate-kobo
	else B=$ROOT/.build/cyberslate-kobo; fi
else
	[ -z "$HOST" ] && HOST=${CYBERSLATE_HOST:-}
	[ -z "$HOST" ] && [ -s "$ROOT/ssh/host" ] && HOST=$(cat "$ROOT/ssh/host")
	[ -z "$HOST" ] && HOST=cyberslate.local
	K() { "$ROOT/tools/kssh" "$HOST" -o ConnectTimeout=10 -o BatchMode=yes "$@"; }
	B=${BUILD_DIR:-$ROOT/.build/cyberslate}
fi

manifest_shared() {
	P=$1   # destination prefix: "cyberslate/" on Kindle, "" on Kobo (/opt/cyberslate)
	for f in device/icons/*.png; do case "$f" in */ssh.png) ;; *) echo "$f ${P}icons/${f##*/} p" ;; esac; done
	for f in device/fonts/*; do echo "$f ${P}fonts/${f##*/} p"; done
	for f in device/dict/en.txt device/dict/LICENSE.txt; do echo "$f ${P}dict/${f##*/} p"; done
	for f in device/pictures/*.png; do [ -f "$f" ] && echo "$f ${P}pictures/${f##*/} p"; done
	for f in device/spoken/*.wav; do [ -f "$f" ] && echo "$f ${P}spoken/${f##*/} p"; done
	for f in device/pages/*.html; do [ -f "$f" ] && echo "$f ${P}pages/${f##*/} p"; done
	for f in py/*.py pyapps/*/*.py pyapps/*/app.json vibe/*/*.py vibe/*/app.json \
		vibe/*/*.svg pyapps/*/*.svg pyapps/*/*.md pyapps/*/modes/*.md pyapps/*/skills/*/SKILL.md \
		examples/*/*.py examples/*/app.json examples/*/*.svg examples/*/shot.png; do
		[ -f "$f" ] && echo "$f ${P}$f p"
	done
	for f in pyapps/*/assets/*.jpg pyapps/*/assets/*.png pyapps/*/assets/tours/*/*; do [ -f "$f" ] && echo "$f ${P}$f p"; done
	for f in pyapps/*/lessons/*.py pyapps/*/lessons/*.json; do [ -f "$f" ] && echo "$f ${P}$f p"; done
	for f in pyapps/*/artifacts/*.json; do [ -f "$f" ] && echo "$f ${P}$f p"; done
	TEXD=bin/cyberslate-texd
	[ -f "$B/bin/cyberslate-texd" ] && TEXD="$B/bin/cyberslate-texd"
	if [ -f "$TEXD" ]; then
		echo "$TEXD ${P}pyapps/math/texd p"
		echo "$TEXD ${P}pyapps/academy/texd p"
		echo "$TEXD ${P}pyapps/logic/texd p"
	fi
	for f in device/migrations/*.sh; do [ -f "$f" ] && echo "$f ${P}migrations/${f##*/} r"; done
}

manifest() {
	for f in cyberslate cyberslate-tts cyberslate-play cyberslate-noise cyberslate-tone cyberslate-bt cyberslate-bitchat; do echo "bin/$f cyberslate/bin/$f r"; done
	for f in cyberslate-mic cyberslate-call cyberslate-duplex cyberslate-hfp.so cyberslate-kaf cyberslate-powerd cyberslate-netd cyberslate-btd; do echo "bin/$f cyberslate/bin/$f p"; done
	[ -f bin/rossini_sco.ko ] && echo "bin/rossini_sco.ko cyberslate/bin/rossini_sco.ko p"
	[ -f bin/hostapd ] && echo "bin/hostapd cyberslate/bin/hostapd p"
	[ -f bin/cyberslate-vault ] && echo "bin/cyberslate-vault cyberslate/bin/cyberslate-vault p"
	echo "device/btstack.sh cyberslate/btstack.sh p"
	echo "device/launch.sh cyberslate/launch.sh r"
	for f in autostart.sh startup.sh dhcp.sh netd-migrate.sh cmds.sh bt-keyboard.sh storytime-sync.sh hostnet.sh transcribe.sh; do echo "device/$f cyberslate/$f p"; done
	echo "device/sshd/sshd.sh sshd/sshd.sh p"
	[ -f bin/sshd/kmdns ] && echo "bin/sshd/kmdns sshd/kmdns p"
	echo "device/whitenoise/wnkit.sh whitenoise/wnkit.sh p"
	manifest_shared "cyberslate/"
}

manifest_kobo() {
	for f in cyberslate cyberslate-tts cyberslate-play cyberslate-noise cyberslate-tone; do echo "$B/bin/$f bin/$f r"; done
	for f in cyberslate-mic cyberslate-call cyberslate-duplex cyberslate-powerd cyberslate-netd cyberslate-btd; do echo "$B/bin/$f bin/$f p"; done
	[ -f "$B/bin/sshd/kmdns" ] && echo "$B/bin/sshd/kmdns bin/sshd/kmdns p"
	[ -f "$ROOT/../.build/kobo-kmod/monza_sco.ko" ] && echo "$ROOT/../.build/kobo-kmod/monza_sco.ko bin/monza_sco.ko p"
	for f in kobo-startup.sh kobo-ssh.sh dhcp.sh cmds.sh storytime-sync.sh hostnet.sh transcribe.sh; do echo "device/$f $f p"; done
	manifest_shared ""
}

if [ $BUILD = 1 ]; then
	if [ $KOBO = 1 ]; then
		echo "building --kobo ($B)…"
		"$ROOT/tools/build.sh" --kobo "$B" > "$B.deploy-build.log" 2>&1 || { tail -20 "$B.deploy-build.log"; echo "build failed" >&2; exit 1; }
	else
		echo "building ($B)…"
		"$ROOT/tools/build.sh" "$B" > "$B.deploy-build.log" 2>&1 || { tail -20 "$B.deploy-build.log"; echo "build failed" >&2; exit 1; }
	fi
	n=$(grep -c 'warning:' "$B.deploy-build.log" || true)
	[ "$n" = 0 ] || echo "build: $n warnings ($B.deploy-build.log)"
fi

W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
if [ $KOBO = 1 ]; then manifest_kobo; else manifest; fi > "$W/manifest"
while read -r src dst cls; do
	[ -f "$src" ] || { echo "missing: $src (build first?)" >&2; exit 1; }
	echo "$(md5 -q "$src" 2>/dev/null || md5sum < "$src" | cut -c1-32) $dst $cls $src"
done < "$W/manifest" > "$W/local"

# the device: verify identity and read existing file hashes + vibe/.shipped ledger
cut -d' ' -f2 "$W/local" > "$W/dests"
if [ $KOBO = 1 ]; then
	echo vibe/.shipped >> "$W/dests"
	{
		echo 'echo "kobo $(cut -d, -f1,2 /mnt/onboard/.kobo/version 2>/dev/null || echo none) $([ -d /opt/cyberslate ] && echo 1 || echo 0)"'
		echo 'cd /opt/cyberslate 2>/dev/null || exit 0'
		echo 'while read -r f; do [ -f "$f" ] && echo "$(md5sum < "$f" | cut -c1-32) $f"; done <<'\''LISTEOF'\'''
		cat "$W/dests"
		echo 'LISTEOF'
		echo 'sed "s|^\\([^ ]*\\) cyberslate/vibe/|\\1 vibe/|; s/^/shipped /" vibe/.shipped 2>/dev/null || true'
	} | K > "$W/remote" ||
		{ echo "can't reach $HOST over SSH (is SSH on? Apps › the status panel › SSH)" >&2; exit 1; }
	if ! grep -q '^kobo N[0-9A-Za-z].* 1$' "$W/remote"; then
		echo "$HOST is not a CyberSlate Kobo ($(head -1 "$W/remote")): nothing sent" >&2
		exit 1
	fi
	KVER=$(awk '$1=="kobo" {print $2; exit}' "$W/remote")
	echo "$HOST: Kobo ($KVER)"
	VIBE_PFX="vibe/"
	SHIPPED_DST="vibe/.shipped"
	BIN_REF="$B/bin/cyberslate"
	DEV_NAME="Kobo"
else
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
	VIBE_PFX="cyberslate/vibe/"
	SHIPPED_DST="cyberslate/vibe/.shipped"
	BIN_REF="bin/cyberslate"
	DEV_NAME="Kindle"
fi

# the vibe-coded apps' files: one the device has changed since it was shipped (or created locally with no ledger line)
# stays as it is there; .shipped (what each was when last sent) is made anew and goes with the rest
: > "$W/shipped"
: > "$W/left"
while read -r sum dst cls src; do
	case "$dst" in ${VIBE_PFX}*) ;; *) echo "$sum $dst $cls $src" >> "$W/local.n"; continue ;; esac
	was=$(awk -v p="$dst" '$1=="shipped" && $3==p {print $2; exit}' "$W/remote")
	has=$(awk -v p="$dst" '$1!="shipped" && $2==p {print $1; exit}' "$W/remote")
	if [ -n "$has" ] && { [ -z "$was" ] || [ "$has" != "$was" ]; }; then
		echo "$dst" >> "$W/left"
		[ -n "$was" ] && echo "$was $dst" >> "$W/shipped"
	else
		echo "$sum $dst $cls $src" >> "$W/local.n"; echo "$sum $dst" >> "$W/shipped"
	fi
done < "$W/local"
echo "$(md5 -q "$W/shipped" 2>/dev/null || md5sum < "$W/shipped" | cut -c1-32) $SHIPPED_DST p $W/shipped" >> "$W/local.n"
mv "$W/local.n" "$W/local"
[ -s "$W/left" ] && { echo "left as they are (created or changed on this $DEV_NAME):"; sed 's/^/  /' "$W/left"; }

: > "$W/changed"
while read -r sum dst cls src; do
	grep -Fqx "$sum $dst" "$W/remote" || echo "$dst $cls $src" >> "$W/changed"
done < "$W/local"
if [ ! -s "$W/changed" ]; then
	echo "nothing to do: the $DEV_NAME has all $(wc -l < "$W/local" | tr -d ' ') files as they are here"
	exit 0
fi
echo "to send:"
cut -d' ' -f1-2 "$W/changed" | sed 's/^/  /'
[ $DRY = 1 ] && exit 0

# stage: one tar stream, the files at their destination paths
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
MD5_BIN=$(md5 -q "$BIN_REF" 2>/dev/null || md5sum < "$BIN_REF" | cut -c1-8)
echo "$REV $(date '+%F %T') cyberslate $(printf '%s' "$MD5_BIN" | cut -c1-8)" > "$W/stage/VERSION"

if [ $KOBO = 1 ]; then
	cat > "$W/stage/swap.sh" <<'EOF'
#!/bin/sh
# (tools/deploy.sh --kobo's swap, on the Kobo) swap.sh NOW RESTART
NOW=$1 RESTART=$2
D=/opt/cyberslate H=/mnt/onboard/cyberslate S=/opt/cyberslate/.deploy L=/mnt/onboard/cyberslate/logs/deploy.txt ST=/tmp/cyberslate/deploy.status
mkdir -p -m 1777 /tmp/cyberslate 2>/dev/null || true
mkdir -p "$H/logs" 2>/dev/null || true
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
WAS=   # audio playing as the app closes: it plays again after (CYBERSLATE_RESUME_PLAY)
[ "$RESTART" = 1 ] && [ "$NOW" = 1 ] && playing && WAS=1
touch $S   # (kobo-startup.sh's guard stands back while .deploy is fresh: deploy_swapping)
A=$(cat /tmp/cyberslate/app.pid 2>/dev/null)
[ -n "$A" ] && kill -0 "$A" 2>/dev/null || A=$(pidof cyberslate 2>/dev/null | awk '{print $1}')
up=
F=$(cat /tmp/cyberslate/front 2>/dev/null); SC=$(cat /tmp/cyberslate/screen 2>/dev/null)
if [ "$RESTART" = 1 ] && [ -n "$A" ] && kill -0 "$A" 2>/dev/null; then
	up=1
	kill "$A" 2>/dev/null || true
	i=0
	while [ $i -lt 80 ] && kill -0 "$A" 2>/dev/null; do usleep 100000 2>/dev/null || sleep 1; i=$((i + 1)); done
	kill -0 "$A" 2>/dev/null && { kill -9 "$A" 2>/dev/null || true; sleep 1; }
fi
VIBE_UG=$(stat -c '%u:%g' "$D/vibe" 2>/dev/null || echo "")
PY_LIST=
while read -r f cls; do
	mkdir -p "$D/$(dirname "$f")"
	[ "$cls" = r ] && [ -f "$D/$f" ] && cp -p "$D/$f" "$D/$f.prev"
	mv -f "$S/$f" "$D/$f" || { say "FAILED at $f"; exit 1; }
	case "$f" in
	bin/* | pyapps/*/texd | *.sh | migrations/*.sh) chmod 755 "$D/$f" ;;
	vibe/*) [ -n "$VIBE_UG" ] && chown "$VIBE_UG" "$D/$f" 2>/dev/null || true; chmod 666 "$D/$f" 2>/dev/null || true ;;
	esac
	case "$f" in *.py) PY_LIST="$PY_LIST $D/$f" ;; esac
done < $S/MANIFEST
if [ -n "$PY_LIST" ] && [ -x /opt/python3/bin/python3.14 ]; then
	/opt/python3/bin/python3.14 -m py_compile $PY_LIST >> $L 2>&1 || true
fi
cp "$S/VERSION" "$D/VERSION" 2>/dev/null || true
mv -f "$S/VERSION" "$H/VERSION"
for m in "$D"/migrations/*.sh; do
	[ -f "$m" ] || continue
	grep -qx "${m##*/}" "$D/migrations/done" 2>/dev/null && continue
	echo "$(date '+%F %T') deploy: migration ${m##*/}" >> $L
	if CYBERSLATE_HOME="$H" CYBERSLATE_ROOT="$D" PATH="/opt/python3/bin:$PATH" sh "$m" >> $L 2>&1; then
		echo "${m##*/}" >> "$D/migrations/done"
	else
		say "FAILED: migration ${m##*/}"; exit 1
	fi
done
sync
touch $S
if grep -q '^bin/cyberslate-powerd ' $S/MANIFEST 2>/dev/null && [ -S /var/run/cyberslate/powerd.sock ] && [ -x "$D/kobo-startup.sh" ]; then
	sh "$D/kobo-startup.sh" powerd-restart >> $L 2>&1
fi
if grep -q '^bin/cyberslate-netd ' $S/MANIFEST 2>/dev/null && [ -S /var/run/cyberslate/netd.sock ] && [ -x "$D/kobo-startup.sh" ]; then
	sh "$D/kobo-startup.sh" netd-restart >> $L 2>&1
fi
if grep -q '^bin/cyberslate-btd ' $S/MANIFEST 2>/dev/null && [ -S /var/run/cyberslate/btd.sock ] && [ -x "$D/kobo-startup.sh" ]; then
	sh "$D/kobo-startup.sh" btd-restart >> $L 2>&1
fi
if grep -q '^kobo-startup.sh ' $S/MANIFEST 2>/dev/null && [ -x "$D/kobo-startup.sh" ]; then
	sh "$D/kobo-startup.sh" guard-restart >> $L 2>&1
fi
if [ "$RESTART" = 1 ] && [ -n "$up" ]; then
	TARGET=apps
	if [ -n "$F" ] && [ "$F" != apps ] && [ "$F" != kindle ] && [ "$F" != kobo ] && "$D/bin/cyberslate" has "$F" >/dev/null 2>&1; then
		TARGET=$F
	fi
	CYBERSLATE_RESUME="$SC" CYBERSLATE_RESUME_PLAY=$WAS sh "$D/kobo-startup.sh" app "$TARGET" >> $L 2>&1
	sleep 3
fi
N=$(cat /tmp/cyberslate/app.pid 2>/dev/null)
say "done: $(cat $H/VERSION); $(wc -l < $S/MANIFEST) files${up:+; the app closed and opened again at ${F:-apps}${SC:+ ($SC)} (pid $N)${WAS:+, what was playing started again}}"
rm -rf $S
EOF

	{
		echo 'set -e'
		echo 'rm -rf /opt/cyberslate/.deploy && mkdir -p /opt/cyberslate/.deploy /mnt/onboard/cyberslate/logs && rm -f /tmp/cyberslate/deploy.status'
		echo "base64 -d <<'TAREOF' | tar -xzf - -C /opt/cyberslate/.deploy"
		COPYFILE_DISABLE=1 tar czf - -C "$W/stage" . | base64
		echo ''
		echo 'TAREOF'
		echo 'cd /opt/cyberslate/.deploy && while read -r f cls; do echo "$(md5sum < "$f" | cut -c1-32) $f"; done < MANIFEST'
	} | K > "$W/staged" || { echo "upload failed" >&2; exit 1; }
	while read -r dst cls src; do
		sum=$(awk -v p="$dst" '$2==p {print $1; exit}' "$W/local")
		grep -Fqx "$sum $dst" "$W/staged" || { echo "$dst arrived damaged: nothing swapped (the stage is /opt/cyberslate/.deploy)" >&2; exit 1; }
	done < "$W/changed"

	K "setsid /bin/sh /opt/cyberslate/.deploy/swap.sh $NOW $RESTART </dev/null >/dev/null 2>&1 &"
	echo "staged $(wc -l < "$W/changed" | tr -d ' ') files; swapping…"
	i=0
	while [ $i -lt 30 ]; do
		sleep 2
		s=$(K 'cat /tmp/cyberslate/deploy.status 2>/dev/null || true' 2>/dev/null || true)
		case "$s" in
		done:*) echo "$s"; exit 0 ;;
		FAILED*) echo "$s" >&2; exit 1 ;;
		waiting:*) echo "$s"; echo "staged, not swapped yet: it swaps by itself (logs/deploy.txt), or run again with --now"; exit 3 ;;
		esac
		i=$((i + 1))
	done
	echo "no word from the swap after 60 s: see /mnt/onboard/cyberslate/logs/deploy.txt" >&2
	exit 1
fi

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
