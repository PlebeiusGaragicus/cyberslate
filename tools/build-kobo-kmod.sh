#!/bin/sh
# tools/build-kobo-kmod.sh: build the Kobo Libra Colour (Monza) BT-CVSD SCO kernel module (src/kmod/rossini_sco.c -> monza_sco.ko).
#
# Built in Docker (amd64, tools/kbuild/Dockerfile: gcc 4.9 armhf) against Kobo's official GPL kernel source
# (kobolabs/Kobo-Reader hw/mt8113-libraC_vision7/kernel.tar.zst.part-{aa,ab}, Linux 4.9.77) and the device's
# /proc/config.gz, then verified with tools/kmod-check.py against Kobo's stock mt66xx .ko CRCs and vermagic.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

REBUILD_KERNEL=0
[ "$1" = --kernel ] && { REBUILD_KERNEL=1; shift; }

IMG=kindle-kbuild:4.9
VOL=kobo-k49
CACHE=${KOBO_KBUILD_DIR:-$ROOT/../.build/kobo-kmod}
ROOTFS=${KOBO_ROOTFS_DIR:-$ROOT/../.build/kobo-rootfs}
mkdir -p "$CACHE"
CACHE=$(cd "$CACHE" && pwd)
ROOTFS=$(cd "$ROOTFS" && pwd)

CFG=$CACHE/config.gz
if [ ! -s "$CFG" ]; then
	[ -s "$ROOTFS/proc-config.gz" ] || { echo "build-kobo-kmod: missing $ROOTFS/proc-config.gz" >&2; exit 1; }
	cp "$ROOTFS/proc-config.gz" "$CFG"
fi

STOCK=$CACHE/stock
if ! ls "$STOCK"/*.ko >/dev/null 2>&1; then
	mkdir -p "$STOCK"
	cp "$ROOTFS/root/drivers/mt8113t-ntx/mt66xx"/*.ko "$STOCK/"
fi

BASE_URL="https://raw.githubusercontent.com/kobolabs/Kobo-Reader/master/hw/mt8113-libraC_vision7"
KTAR=$CACHE/kernel.tar
if [ ! -s "$KTAR" ]; then
	for p in aa ab; do
		if [ ! -s "$CACHE/kernel.tar.zst.part-$p" ]; then
			echo "build-kobo-kmod: fetching kernel.tar.zst.part-$p from kobolabs/Kobo-Reader..."
			curl -fL -o "$CACHE/kernel.tar.zst.part-$p.tmp" "$BASE_URL/kernel.tar.zst.part-$p"
			mv "$CACHE/kernel.tar.zst.part-$p.tmp" "$CACHE/kernel.tar.zst.part-$p"
		fi
	done
	echo "build-kobo-kmod: decompressing kernel.tar.zst..."
	cat "$CACHE/kernel.tar.zst.part-aa" "$CACHE/kernel.tar.zst.part-ab" | zstd -d -o "$KTAR.tmp"
	mv "$KTAR.tmp" "$KTAR"
fi

docker info >/dev/null 2>&1 || { echo "build-kobo-kmod: Docker isn't running" >&2; exit 1; }
docker image inspect $IMG >/dev/null 2>&1 || docker build --platform linux/amd64 -t $IMG tools/kbuild
docker volume inspect $VOL >/dev/null 2>&1 || docker volume create $VOL
run() { docker run --rm --platform linux/amd64 -v $VOL:/k -v "$ROOT:/repo:ro" -v "$CACHE:/cache:ro" "$@"; }

MAKE="make O=/k/out ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- CC=arm-linux-gnueabihf-gcc-4.9"

if [ "$REBUILD_KERNEL" = 1 ] || ! run $IMG test -f /k/out/Module.symvers; then
	echo "build-kobo-kmod: building Kobo 4.9.77 kernel in Docker volume $VOL (once, ~20 min on Apple Silicon)..."
	run $IMG bash -c "set -e
		rm -rf /k/src /k/out; mkdir -p /k/src /k/out
		tar xf /cache/kernel.tar -C /k/src
		KDIR=\$(find /k/src -maxdepth 3 -name Kbuild -printf '%h\n' | head -n 1)
		[ -n \"\$KDIR\" ] || KDIR=\$(find /k/src -maxdepth 3 -name Makefile -exec grep -l '^VERSION = 4' {} + | head -n 1 | xargs dirname)
		echo \"KDIR=\$KDIR\" > /k/kdir
		gunzip -c /cache/config.gz > /k/out/.config
		cd \"\$KDIR\"
		$MAKE olddefconfig >/dev/null
		$MAKE -j\$(nproc) vmlinux modules > /k/out/build.log 2>&1 || { tail -40 /k/out/build.log; exit 1; }
	"
fi

mkdir -p "$CACHE/bin"
run -v "$CACHE/bin:/bin-out" $IMG bash -c "set -e
	. /k/kdir
	rm -rf /k/m/monza_sco; mkdir -p /k/m/monza_sco
	cp /repo/src/kmod/rossini_sco.c /k/m/monza_sco/monza_sco.c
	echo 'obj-m := monza_sco.o' > /k/m/monza_sco/Kbuild
	cd \"\$KDIR\"
	$MAKE M=/k/m/monza_sco modules 2>&1 | grep -v -E '^  (CC|LD|Building|MODPOST)|^make' || true
	test -f /k/m/monza_sco/monza_sco.ko
	arm-linux-gnueabihf-strip --strip-debug -o /bin-out/monza_sco.ko /k/m/monza_sco/monza_sco.ko
	cp /k/out/Module.symvers /bin-out/.Module.symvers
"
python3 tools/kmod-check.py "$CACHE/bin/.Module.symvers" "$CACHE/bin/monza_sco.ko" "$STOCK"/*.ko
ls -lh "$CACHE/bin/monza_sco.ko"
