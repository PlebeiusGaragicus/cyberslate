#!/bin/sh
# build-hostapd.sh BUILD_DIR — hostapd for the Kindle's own Wi-Fi network (rossini/hostnet.sh) → rossini/bin/hostapd
# (2026-11-12, docs/proposal-webconfig.md). Amazon's wpa_supplicant has no AP mode ("AP mode support not included in
# the build"), so: hostapd 2.11 (nl80211; its own crypto, CONFIG_TLS=internal: no OpenSSL) on libnl 3.11.0 (libnl-3 and
# libnl-genl-3 only), static musl armhf via zig, as rossini is. Fetched once into BUILD_DIR, SHA-256 checked against the
# pins below (the tarballs' PGP signatures were checked when they were pinned: NOTES 2026-11-12, hostapd by Jouni
# Malinen EC4AA0A9…EFC895FA, libnl by Thomas Haller 49EA7C67…4DFC5728); built once (delete BUILD_DIR/hostapd-2.11 to
# build again). Called by tools/build-rossini.sh.
# tools/build-hostapd.sh --chit BUILD_DIR (2026-11-12): the same for the credit chits (Cortex-A9: the PW4's A7 builds die
# with "Illegal instruction") → rossini/bin/hostapd-chit, built in BUILD_DIR/chit-hostapd (deployed as
# /mnt/us/chit/bin/hostapd; chit/hostnet.sh).
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CPU=cortex_a7 OUT=hostapd
[ "$1" = --chit ] && { CPU=cortex_a9 OUT=hostapd-chit; shift; }
B=${1:?usage: tools/build-hostapd.sh [--chit] BUILD_DIR}
[ "$OUT" = hostapd-chit ] && B=$B/chit-hostapd
mkdir -p "$B"
B=$(cd "$B" && pwd)
HV=2.11 HSUM=2b3facb632fd4f65e32f4bf82a76b4b72c501f995a4f62e330219fe7aed1747a
NV=3.11.0 NSUM=2a56e1edefa3e68a7c00879496736fdbf62fc94ed3232c0baba127ecfa76874d
CC="zig cc -target arm-linux-musleabihf -mcpu=$CPU"
fetch() {   # URL FILE SHA256
	if [ ! -f "$B/$2" ]; then
		curl -sSfL -o "$B/$2.part" "$1" || { echo "$2: can't fetch $1" >&2; rm -f "$B/$2.part"; exit 1; }
		mv "$B/$2.part" "$B/$2"
	fi
	sha256_check() {
		if command -v shasum >/dev/null 2>&1; then [ "$(shasum -a 256 "$1" | cut -d' ' -f1)" = "$2" ]
		else [ "$(sha256sum "$1" | cut -d' ' -f1)" = "$2" ]; fi
	}
	sha256_check "$B/$2" "$3" || { echo "$2: SHA-256 is not the pinned one" >&2; rm -f "$B/$2"; exit 1; }
}
fetch "https://w1.fi/releases/hostapd-$HV.tar.gz" "hostapd-$HV.tar.gz" $HSUM
fetch "https://github.com/thom311/libnl/releases/download/libnl$(echo $NV | tr . _)/libnl-$NV.tar.gz" "libnl-$NV.tar.gz" $NSUM
N=$B/libnl-$NV
if [ ! -f "$N/lib/.libs/libnl-genl-3.a" ]; then
	rm -rf "$N" && tar xzf "$B/libnl-$NV.tar.gz" -C "$B"
	(cd "$N" && ./configure --host=arm-linux-musleabihf --enable-static --disable-shared --disable-cli --disable-debug \
		CC="$CC" AR="zig ar" RANLIB="zig ranlib" > "$B/libnl-configure.log" 2>&1 &&
		make -j8 lib/libnl-3.la lib/libnl-genl-3.la > "$B/libnl-make.log" 2>&1) || { echo "libnl: see $B/libnl-*.log" >&2; exit 1; }
fi
H=$B/hostapd-$HV/hostapd
if [ ! -x "$H/hostapd" ]; then
	rm -rf "$B/hostapd-$HV" && tar xzf "$B/hostapd-$HV.tar.gz" -C "$B"
	cat > "$H/.config" <<EOF
CONFIG_DRIVER_NL80211=y
CONFIG_LIBNL32=y
CONFIG_TLS=internal
CONFIG_INTERNAL_LIBTOMMATH=y
CONFIG_INTERNAL_LIBTOMMATH_FAST=y
CONFIG_CTRL_IFACE=y
CONFIG_NO_RADIUS=y
CONFIG_NO_ACCOUNTING=y
CONFIG_NO_VLAN=y
CONFIG_IPV6=n
CONFIG_IEEE80211N=y
CONFIG_IEEE80211AC=y
CFLAGS += -I$N/include -Os
LIBS += -L$N/lib/.libs
LDFLAGS += -static -s
EOF
	make -C "$H" -j8 CC="$CC" hostapd > "$B/hostapd-make.log" 2>&1 || { echo "hostapd: see $B/hostapd-make.log" >&2; exit 1; }
fi
mkdir -p "$ROOT/bin"
cmp -s "$H/hostapd" "$ROOT/bin/$OUT" 2>/dev/null || cp "$H/hostapd" "$ROOT/bin/$OUT"
ls -l "$ROOT/bin/$OUT"
