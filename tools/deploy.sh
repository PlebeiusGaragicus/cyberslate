#!/bin/sh
# deploy.sh — build and deploy CyberSlate to a Kobo Libra Colour over SSH.
#
#   tools/deploy.sh [--kobo] [--no-build] [--wait] [--dry] [HOST]
#     HOST: the slate's name, cyberslate-XXXX.local (default: $CYBERSLATE_KOBO_HOST, $CYBERSLATE_HOST, or ssh/kobo_host,
#     which a deploy writes: the name the slate answers to, the last four of its serial number). An address
#     (192.168.x.y) is for a slate that has never been deployed to, or whose SSH and with it the name are off.
#     --kobo is accepted as a harmless alias.
#
# 1. Builds (tools/build.sh $BUILD_DIR) unless --no-build.
# 2. Verifies the target is a CyberSlate Kobo (/mnt/onboard/.kobo/version + /opt/cyberslate).
# 3. Compares every file of the manifest with the device by md5; only what differs is sent, as one tar stream into
#    /opt/cyberslate/.deploy/, and verified by md5 there.
# 4. The swap runs on the device, detached (survives SSH disconnect): files that need no restart move into place at
#    once; if a binary changed, it stops our app cleanly (TERM, 8 s, KILL), saves .prev backups, swaps the new files
#    in, compiles changed .py files, restarts any updated daemon, and reopens what was in front (resuming audio if it
#    was playing). --wait: wait for audio to stop before swapping (--now is accepted as a no-op).
# 5. VERSION says what is installed (commit, dirty flag, binary md5); logs/deploy.txt records each deploy.
#
# A vibe-coded app changed on the device is left alone: vibe/ID/ belongs to the device's Vibe code agent.
# --dry: stop after step 3's list (nothing sent). Exit: 0 deployed or nothing to do, 3 staged waiting (--wait), 1 failed.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
[ -d /opt/homebrew/bin ] && PATH="$PATH:/opt/homebrew/bin"
BUILD=1 NOW=1 DRY=0 HOST=""
for a in "$@"; do
	case "$a" in
	--kobo) ;; --no-build) BUILD=0 ;; --now) NOW=1 ;; --wait) NOW=0 ;; --dry) DRY=1 ;;
	-*) echo "usage: tools/deploy.sh [--kobo] [--no-build] [--wait] [--dry] [HOST]" >&2; exit 1 ;;
	*) HOST=$a ;;
	esac
done

[ -z "$HOST" ] && HOST=${CYBERSLATE_KOBO_HOST:-}
[ -z "$HOST" ] && HOST=${CYBERSLATE_HOST:-}
[ -z "$HOST" ] && [ -s "$ROOT/ssh/kobo_host" ] && HOST=$(cat "$ROOT/ssh/kobo_host")
[ -z "$HOST" ] && HOST=kobo.local
K() { "$ROOT/tools/kssh" "$HOST" -o ConnectTimeout=10 -o BatchMode=yes "$@"; }
if [ -n "$BUILD_DIR" ]; then B=$BUILD_DIR
elif [ -d "$ROOT/../.build" ]; then B=$ROOT/../.build/cyberslate-kobo
else B=$ROOT/.build/cyberslate-kobo; fi

manifest() {
	for f in cyberslate cyberslate-tts cyberslate-play cyberslate-noise cyberslate-tone cyberslate-bitchat; do echo "$B/bin/$f bin/$f r"; done
	for f in cyberslate-mic cyberslate-call cyberslate-duplex cyberslate-powerd cyberslate-netd cyberslate-btd; do echo "$B/bin/$f bin/$f p"; done
	[ -f "$B/bin/sshd/kmdns" ] && echo "$B/bin/sshd/kmdns bin/sshd/kmdns p"
	if [ -f "$ROOT/../.build/kobo-kmod/bin/monza_sco.ko" ]; then echo "$ROOT/../.build/kobo-kmod/bin/monza_sco.ko bin/monza_sco.ko p"
	elif [ -f "$ROOT/../.build/kobo-kmod/monza_sco.ko" ]; then echo "$ROOT/../.build/kobo-kmod/monza_sco.ko bin/monza_sco.ko p"; fi
	if [ -f "$ROOT/../.build/tailscale-kobo/tailscaled" ]; then echo "$ROOT/../.build/tailscale-kobo/tailscaled bin/tailscaled p"; fi
	for f in kobo-startup.sh kobo-ssh.sh dhcp.sh hostnet.sh transcribe.sh; do echo "device/$f $f p"; done
	[ -f "device/whitenoise/wnkit.sh" ] && echo "device/whitenoise/wnkit.sh whitenoise/wnkit.sh p"
	for f in device/icons/*.png; do case "$f" in */ssh.png) ;; *) echo "$f icons/${f##*/} p" ;; esac; done
	for f in device/fonts/*; do [ -f "$f" ] && echo "$f fonts/${f##*/} p"; done
	for f in device/fonts/books/*; do [ -f "$f" ] && echo "$f fonts/books/${f##*/} p"; done
	for f in device/dict/en.txt device/dict/LICENSE.txt device/dict/hyph_en_US.dic; do [ -f "$f" ] && echo "$f dict/${f##*/} p"; done
	for f in device/pictures/*.png; do [ -f "$f" ] && echo "$f pictures/${f##*/} p"; done
	for f in device/spoken/*.wav; do [ -f "$f" ] && echo "$f spoken/${f##*/} p"; done
	for f in device/pages/*.html; do [ -f "$f" ] && echo "$f pages/${f##*/} p"; done
	for f in py/*.py pyapps/*/*.py pyapps/*/app.json vibe/*/*.py vibe/*/app.json \
		vibe/*/*.svg pyapps/*/*.svg pyapps/*/*.md pyapps/*/modes/*.md pyapps/*/skills/*/SKILL.md \
		examples/*/*.py examples/*/app.json examples/*/*.svg examples/*/shot.png; do
		[ -f "$f" ] && echo "$f $f p"
	done
	for f in pyapps/*/assets/*.jpg pyapps/*/assets/*.png pyapps/*/assets/tours/*/*; do [ -f "$f" ] && echo "$f $f p"; done
	for f in pyapps/*/lessons/*.py pyapps/*/lessons/*.json; do [ -f "$f" ] && echo "$f $f p"; done
	for f in pyapps/*/artifacts/*.json; do [ -f "$f" ] && echo "$f $f p"; done
	TEXD=bin/cyberslate-texd
	[ -f "$B/bin/cyberslate-texd" ] && TEXD="$B/bin/cyberslate-texd"
	if [ -f "$TEXD" ]; then
		echo "$TEXD pyapps/math/texd p"
		echo "$TEXD pyapps/academy/texd p"
		echo "$TEXD pyapps/logic/texd p"
	fi
	for f in device/migrations/*.sh; do [ -f "$f" ] && echo "$f migrations/${f##*/} r"; done
}

if [ $BUILD = 1 ]; then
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

cut -d' ' -f2 "$W/local" > "$W/dests"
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
[ -s "$W/left" ] && { echo "left as they are (created or changed on this Kobo):"; sed 's/^/  /' "$W/left"; }

: > "$W/changed"
while read -r sum dst cls src; do
	grep -Fqx "$sum $dst" "$W/remote" || echo "$dst $cls $src" >> "$W/changed"
done < "$W/local"
if [ ! -s "$W/changed" ]; then
	echo "nothing to do: the Kobo has all $(wc -l < "$W/local" | tr -d ' ') files as they are here"
	exit 0
fi
echo "to send:"
cut -d' ' -f1-2 "$W/changed" | sed 's/^/  /'
[ $DRY = 1 ] && exit 0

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

cat > "$W/stage/swap.sh" <<'EOF'
#!/bin/sh
# (tools/deploy.sh's swap, on the Kobo) swap.sh NOW RESTART
NOW=$1 RESTART=$2
D=/opt/cyberslate H=/mnt/onboard/cyberslate S=/opt/cyberslate/.deploy L=/mnt/onboard/cyberslate/logs/deploy.txt ST=/tmp/cyberslate/deploy.status
mkdir -p -m 1777 /tmp/cyberslate 2>/dev/null || true
mkdir -p "$H/logs" 2>/dev/null || true
say() { echo "$(date '+%F %T') deploy: $*" >> $L; echo "$*" > $ST; }
ticks() {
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
WAS=
[ "$RESTART" = 1 ] && [ "$NOW" = 1 ] && playing && WAS=1
touch $S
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
chmod 755 "$D" 2>/dev/null || true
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
rm -rf "$D/pyapps/music" "$D/pyapps/ocr" 2>/dev/null || true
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
if grep -q '^bin/tailscaled ' $S/MANIFEST 2>/dev/null; then
	ln -sf tailscaled "$D/bin/tailscale"
	[ -S /var/run/cyberslate/tailscaled.sock ] && [ -x "$D/kobo-startup.sh" ] && sh "$D/kobo-startup.sh" tailscale-restart >> $L 2>&1
fi
if grep -q '^kobo-startup.sh ' $S/MANIFEST 2>/dev/null && [ -f /tmp/cyberslate/guard.pid ] && [ -x "$D/kobo-startup.sh" ]; then
	sh "$D/kobo-startup.sh" guard-restart >> $L 2>&1
fi
[ -x "$D/kobo-startup.sh" ] && sh "$D/kobo-startup.sh" kmdns >> $L 2>&1   # (its name on the network, answered from now on)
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
	done:*)
		echo "$s"
		# the slate is found by its name from here on, whatever address it was reached at this time
		# (only a name that reaches it from here: a network that drops mDNS keeps the address)
		nm=$(K 'sh /opt/cyberslate/kobo-startup.sh name' 2>/dev/null | tr -cd 'a-z0-9.-')
		case "$nm" in
		kobo.local | .local | "") ;;
		*.local)
			if [ "$(cat "$ROOT/ssh/kobo_host" 2>/dev/null)" != "$nm" ] &&
			   [ "$(echo 'echo here' | "$ROOT/tools/kssh" "$nm" -o ConnectTimeout=6 -o BatchMode=yes 2>/dev/null)" = here ]; then
				mkdir -p "$ROOT/ssh"; echo "$nm" > "$ROOT/ssh/kobo_host"
				echo "the slate is $nm: kept in ssh/kobo_host, the host of tools/kssh and tools/deploy.sh"
			fi
			;;
		esac
		exit 0 ;;
	FAILED*) echo "$s" >&2; exit 1 ;;
	waiting:*) echo "$s"; echo "staged, not swapped yet: it swaps by itself (logs/deploy.txt), or run again with --now"; exit 3 ;;
	esac
	i=$((i + 1))
done
echo "no word from the swap after 60 s: see /mnt/onboard/cyberslate/logs/deploy.txt" >&2
exit 1
