#!/bin/sh
# tools/build-kmod.sh: the Basic 2024's kernel modules, src/kmod/*.c → bin/*.ko (2026-11-28).
#
# Built in Docker (amd64, tools/kbuild/Dockerfile: gcc 4.9 armhf) against Amazon's own kernel source from the
# 5.19.6 GPL release (gplrelease/linux-4.9.tar.gz, Linux 4.9.77-lab126) and the Basic's /proc/config.gz
# (recon/bt-mic/config-4.9.77-lab126.gz). The first run builds that kernel once (~25 min under emulation) in
# the Docker volume kindle-k49 to get Module.symvers; after that a module takes seconds. tools/kmod-check.py
# then compares every symbol CRC with the ones Amazon's own modules carry and the vermagic with theirs.
#   tools/build-kmod.sh            build every module
#   tools/build-kmod.sh --kernel   (re)build the kernel in the volume first
set -e
cd "$(dirname "$0")/.."
ROOT=$PWD
IMG=kindle-kbuild:4.9
VOL=kindle-k49
GPL=firmware/rossini-5.19.6/gpl/gplrelease
TARBALL=$GPL/linux-4.9.tar.gz
TAR_SHA=c336f75615693df9d53f4d3418e99062f82fa68da0529f976e8d0f3131dd63e1
# The whole release (390 MB): Amazon's "Source Code Notice for Kindle E-Reader Devices" page, the build that
# matches /etc/version.txt's 483254 (042-juno_1906_rossini_bellatrix-483254).
REL_URL=https://fireos-eink-src.s3.amazonaws.com/taton2ubX08S0r6JGJK7KjgcDw/Kindle_src_5.19.6_4832540042.tar.gz
MAKE="make O=/k/out ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- CC=arm-linux-gnueabihf-gcc-4.9"

docker info >/dev/null 2>&1 || { echo "build-kmod: Docker isn't running (open -a Docker)" >&2; exit 1; }
docker image inspect $IMG >/dev/null 2>&1 || docker build --platform linux/amd64 -t $IMG tools/kbuild
docker volume inspect $VOL >/dev/null 2>&1 || docker volume create $VOL >/dev/null
run() { docker run --rm --platform linux/amd64 -v $VOL:/k -v "$ROOT:/repo:ro" "$@"; }

if [ "$1" = --kernel ] || ! run $IMG test -f /k/out/Module.symvers; then
	if [ ! -f "$TARBALL" ]; then
		mkdir -p "$GPL"
		echo "build-kmod: fetching Amazon's 5.19.6 GPL release (390 MB)"
		curl -fL -o "$GPL/../release.tar.gz" "$REL_URL"
		tar xzf "$GPL/../release.tar.gz" -C "$GPL/.." gplrelease/linux-4.9.tar.gz
		rm "$GPL/../release.tar.gz"
	fi
	echo "$TAR_SHA  $TARBALL" | shasum -a 256 -c - >/dev/null || { echo "build-kmod: $TARBALL checksum differs" >&2; exit 1; }
	echo "build-kmod: building 4.9.77-lab126 in the volume (once)"
	# A Linux volume: the tree has names that differ only in case, which a Mac folder would merge.
	run $IMG bash -c "set -e; rm -rf /k/src /k/out; mkdir -p /k/src /k/out; tar xzf /repo/$TARBALL -C /k/src
		gunzip -c /repo/recon/bt-mic/config-4.9.77-lab126.gz > /k/out/.config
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
	python3 -I tools/kmod-check.py bin/.Module.symvers bin/$m.ko \
		firmware/rossini-5.19.6/rootfs/lib/modules/4.9.77-lab126/extra/*.ko
done
