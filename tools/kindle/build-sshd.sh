#!/bin/sh
# build-sshd.sh [BUILD_DIR] — cross-compile the Kindle SSH server (dropbearmulti, kmdns, pwrkey)
# from source into bin/sshd/ using zig cc (static ARMv7 musl, compatible with Basic 2024, Oasis 3, PW4, PW2).
#
# No prebuilt binaries are shipped in this repository. Run this before installing SSH on a jailbroken Kindle.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
B=${1:-$ROOT/.build/sshd}
mkdir -p "$B" "$ROOT/bin/sshd"
B=$(cd "$B" && pwd)

DB_VER=2025.89
DB_URL="https://matt.ucc.asn.au/dropbear/releases/dropbear-$DB_VER.tar.bz2"
DB_SHA="0d1f7ca711cfc336dc8a85e672cab9cfd8223a02fe2da0a4a7aeb58c9e113634"
CPU=${SSH_CPU:-cortex_a9}   # Cortex-A9 runs on every ARMv7 Kindle (PW2/PW4/Oasis/Basic 2024)
CC="zig cc -target arm-linux-musleabihf -mcpu=$CPU"
NCPU=$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)

sha256_of() {
	if command -v shasum >/dev/null 2>&1; then shasum -a 256 "$1" | cut -d' ' -f1
	else sha256sum "$1" | cut -d' ' -f1; fi
}

TAR="$B/dropbear-$DB_VER.tar.bz2"
if [ ! -f "$TAR" ]; then
	echo "build-sshd: fetching dropbear-$DB_VER.tar.bz2..."
	curl -sSfL -o "$TAR.part" "$DB_URL" || { rm -f "$TAR.part"; exit 1; }
	mv "$TAR.part" "$TAR"
fi
GOT=$(sha256_of "$TAR")
[ "$GOT" = "$DB_SHA" ] || { echo "build-sshd: dropbear-$DB_VER SHA-256 mismatch ($GOT)" >&2; rm -f "$TAR"; exit 1; }

SRC="$B/dropbear-$DB_VER"
if [ ! -x "$ROOT/bin/sshd/dropbearmulti" ]; then
	rm -rf "$SRC" && tar -xjf "$TAR" -C "$B"
	cat > "$SRC/localoptions.h" <<'EOF'
#define DROPBEAR_SVR_PASSWORD_AUTH 0
#define DROPBEAR_SVR_PAM_AUTH 0
#define DROPBEAR_SFTPSERVER 0
#define DROPBEAR_DEFPORT "2222"
EOF
	echo "build-sshd: configuring & building dropbearmulti (key-only, static ARM)..."
	(cd "$SRC" && \
		./configure --host=arm-linux-musleabihf --enable-static --disable-zlib \
			--disable-lastlog --disable-utmp --disable-utmpx --disable-wtmp --disable-wtmpx \
			--disable-pututline --disable-pututxline --disable-pam \
			CC="$CC" AR="zig ar" RANLIB="zig ranlib" > "$B/dropbear-configure.log" 2>&1 && \
		make -j"$NCPU" PROGRAMS="dropbear dropbearkey scp" MULTI=1 STATIC=1 LDFLAGS=-s \
			> "$B/dropbear-make.log" 2>&1) || {
		echo "build-sshd: dropbear build failed — see $B/dropbear-*.log" >&2
		tail -20 "$B/dropbear-make.log" 2>/dev/null || tail -20 "$B/dropbear-configure.log"
		exit 1
	}
	cp "$SRC/dropbearmulti" "$ROOT/bin/sshd/dropbearmulti"
fi

echo "build-sshd: compiling kmdns and pwrkey..."
$CC -static -Os -s -Wall -Wextra -o "$ROOT/bin/sshd/kmdns" "$ROOT/device/sshd/kmdns.c"
$CC -static -Os -s -Wall -Wextra -o "$ROOT/bin/sshd/pwrkey" "$ROOT/device/sshd/pwrkey.c"
ls -l "$ROOT/bin/sshd/dropbearmulti" "$ROOT/bin/sshd/kmdns" "$ROOT/bin/sshd/pwrkey"
