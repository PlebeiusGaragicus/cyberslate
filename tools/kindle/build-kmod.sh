#!/bin/sh
# tools/kindle/build-kmod.sh: build the Basic 2024's BT-CVSD SCO kernel module (src/kmod/*.c → bin/*.ko).
#
# Built in Docker (amd64, tools/kbuild/Dockerfile: gcc 4.9 armhf) against Amazon's own kernel source from the
# 5.19.6 GPL release (gplrelease/linux-4.9.tar.gz, Linux 4.9.77-lab126) and your Kindle's /proc/config.gz
# (fetched once over SSH into .build/kmod/config.gz). The first run builds that kernel once (~25 min under
# emulation on Apple Silicon, faster on x86_64 Linux) in the Docker volume kindle-k49 to get Module.symvers;
# after that, rebuilding a module takes seconds.
#
# tools/kmod-check.py then verifies every symbol CRC and vermagic against Amazon's stock modules fetched from
# /lib/modules/$(uname -r)/extra/*.ko on your Kindle (.build/kmod/stock/).
#
#   tools/kindle/build-kmod.sh [--kernel] [HOST]
#     --kernel   (re)build the kernel in the Docker volume first
#     HOST       optional Kindle hostname/IP (defaults to $CYBERSLATE_HOST / ssh/host)
#     KBUILD_DIR optional cache dir for GPL tarball, config.gz, stock .ko (default .build/kmod)
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"

REBUILD_KERNEL=0
HOST=
for a in "$@"; do
	case "$a" in
	--kernel) REBUILD_KERNEL=1 ;;
	-h|--help)
		echo "usage: tools/kindle/build-kmod.sh [--kernel] [HOST]" >&2
		exit 0 ;;
	-*)
		echo "usage: tools/kindle/build-kmod.sh [--kernel] [HOST]" >&2
		exit 2 ;;
	*) HOST=$a ;;
	esac
done

K() {
	if [ -n "$HOST" ]; then "$ROOT/tools/kssh" "$HOST" "$@"
	else "$ROOT/tools/kssh" "$@"; fi
}

sha256_check() {
	if command -v sha256sum >/dev/null 2>&1; then
		printf '%s  %s\n' "$1" "$2" | sha256sum -c - >/dev/null
	else
		printf '%s  %s\n' "$1" "$2" | shasum -a 256 -c - >/dev/null
	fi
}

IMG=kindle-kbuild:4.9
VOL=kindle-k49
CACHE=${KBUILD_DIR:-$ROOT/.build/kmod}
mkdir -p "$CACHE"
CACHE=$(cd "$CACHE" && pwd)

GPL=$CACHE/gplrelease
TARBALL=$GPL/linux-4.9.tar.gz
# Reuse the outer repo's firmware pull (kindle/firmware/) if it has the GPL download
if [ ! -f "$TARBALL" ] && [ -f "$ROOT/../kindle/firmware/rossini-5.19.6/gpl/gplrelease/linux-4.9.tar.gz" ]; then
	mkdir -p "$GPL"
	ln -s "$ROOT/../kindle/firmware/rossini-5.19.6/gpl/gplrelease/linux-4.9.tar.gz" "$TARBALL"
fi
TAR_SHA=c336f75615693df9d53f4d3418e99062f82fa68da0529f976e8d0f3131dd63e1
# Amazon's "Source Code Notice for Kindle E-Reader Devices" 5.19.6 release (390 MB), matching 042-juno_1906_rossini_bellatrix-483254
REL_URL=https://fireos-eink-src.s3.amazonaws.com/taton2ubX08S0r6JGJK7KjgcDw/Kindle_src_5.19.6_4832540042.tar.gz
MAKE="make O=/k/out ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- CC=arm-linux-gnueabihf-gcc-4.9"

CFG=$CACHE/config.gz
STOCK=$CACHE/stock

# Fetch /proc/config.gz and Amazon's stock .ko modules from the Kindle once (for MODVERSIONS & vermagic check)
if [ ! -s "$CFG" ]; then
	echo "build-kmod: fetching /proc/config.gz from Kindle over SSH..."
	K 'cat /proc/config.gz' > "$CFG.tmp" || { rm -f "$CFG.tmp"; echo "build-kmod: failed to fetch /proc/config.gz (is SSH on?)" >&2; exit 1; }
	gzip -t "$CFG.tmp" 2>/dev/null || { rm -f "$CFG.tmp"; echo "build-kmod: /proc/config.gz is not valid gzip" >&2; exit 1; }
	mv "$CFG.tmp" "$CFG"
fi

if ! ls "$STOCK"/*.ko >/dev/null 2>&1; then
	echo "build-kmod: fetching stock kernel modules from Kindle for CRC/vermagic verification..."
	rm -rf "$STOCK.tmp"
	mkdir -p "$STOCK.tmp"
	K 'kver=$(uname -r); tar cf - -C "/lib/modules/$kver/extra" .' | tar xf - -C "$STOCK.tmp" || {
		rm -rf "$STOCK.tmp"
		echo "build-kmod: failed to fetch /lib/modules/\$(uname -r)/extra/*.ko over SSH" >&2
		exit 1
	}
	ls "$STOCK.tmp"/*.ko >/dev/null 2>&1 || { rm -rf "$STOCK.tmp"; echo "build-kmod: no .ko files found in /lib/modules/*/extra/" >&2; exit 1; }
	rm -rf "$STOCK"
	mv "$STOCK.tmp" "$STOCK"
fi

docker info >/dev/null 2>&1 || { echo "build-kmod: Docker isn't running (start Docker Desktop / dockerd first)" >&2; exit 1; }
docker image inspect $IMG >/dev/null 2>&1 || docker build --platform linux/amd64 -t $IMG tools/kbuild
docker volume inspect $VOL >/dev/null 2>&1 || docker volume create $VOL >/dev/null
run() { docker run --rm --platform linux/amd64 -v $VOL:/k -v "$ROOT:/repo:ro" -v "$CACHE:/cache:ro" "$@"; }

if [ "$REBUILD_KERNEL" = 1 ] || ! run $IMG test -f /k/out/Module.symvers; then
	if [ ! -f "$TARBALL" ]; then
		mkdir -p "$GPL"
		echo "build-kmod: fetching Amazon's 5.19.6 GPL release (390 MB)..."
		curl -fL -o "$CACHE/release.tar.gz" "$REL_URL"
		tar xzf "$CACHE/release.tar.gz" -C "$CACHE" gplrelease/linux-4.9.tar.gz
		rm -f "$CACHE/release.tar.gz"
	fi
	sha256_check "$TAR_SHA" "$TARBALL" || { echo "build-kmod: $TARBALL checksum differs" >&2; exit 1; }
	echo "build-kmod: building 4.9.77-lab126 in Docker volume $VOL (once, ~25 min on Apple Silicon)..."
	# A Linux volume: the kernel tree has filenames that differ only in case, which macOS would merge.
	run $IMG bash -c "set -e; rm -rf /k/src /k/out; mkdir -p /k/src /k/out; tar xzf /cache/gplrelease/linux-4.9.tar.gz -C /k/src
		gunzip -c /cache/config.gz > /k/out/.config
		cd /k/src && $MAKE olddefconfig >/dev/null && $MAKE -j\$(nproc) vmlinux modules > /k/out/build.log 2>&1 \
		|| { tail -30 /k/out/build.log; exit 1; }"
fi

mkdir -p bin
for c in src/kmod/*.c; do
	m=$(basename "$c" .c)
	run -v "$ROOT/bin:/bin-out" $IMG bash -c "set -e; rm -rf /k/m/$m; mkdir -p /k/m/$m
		cp /repo/$c /k/m/$m/; echo 'obj-m := $m.o' > /k/m/$m/Kbuild
		cd /k/src && $MAKE M=/k/m/$m modules 2>&1 | grep -v -E '^  (CC|LD|Building|MODPOST)|^make' || true
		test -f /k/m/$m/$m.ko && arm-linux-gnueabihf-strip --strip-debug -o /bin-out/$m.ko /k/m/$m/$m.ko && cp /k/out/Module.symvers /bin-out/.Module.symvers"
	[ -f "bin/$m.ko" ] || { echo "build-kmod: $m.ko wasn't built" >&2; exit 1; }
	python3 -I tools/kmod-check.py bin/.Module.symvers "bin/$m.ko" "$STOCK"/*.ko
done
