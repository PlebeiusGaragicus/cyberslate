#!/bin/sh
# tools/build-python.sh BUILD_DIR — CPython 3.14.7 for the Kobo Libra Colour (Cortex-A7, glibc 2.19 target, as the
# glibc helpers), cross-compiled on the Mac with zig cc: what the Python apps run on (cyberslate/py, cyberslate/pyapps;
# docs/writing-a-python-app.md). tools/deploy-python.sh sends it. A Kindle's: GLIBC_TGT=arm-linux-gnueabihf.2.20
# PY_PREFIX=/mnt/us/python3, in a build dir of its own (the prefix and target are configured in once).
#
# Fetches (SHA-256 checked) CPython, zlib, libffi and SQLite into BUILD_DIR, builds zlib/libffi/SQLite static, then
# CPython with its extension modules as .so files, and installs it to BUILD_DIR/out/PY_PREFIX (the tree that goes to
# PY_PREFIX, /opt/python3, on the device). No OpenSSL (no _ssl/_hashlib: hashlib falls back to the built-in HACL* hashes),
# no readline/curses/bz2/lzma/Tk. The build Python is the Mac's own 3.14 (/opt/homebrew/bin/python3.14): a cross
# build needs the same X.Y.
set -eu
B=${1:?usage: tools/build-python.sh BUILD_DIR}
mkdir -p "$B"; B=$(cd "$B" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
PYV=3.14.7
BUILDPY=/opt/homebrew/bin/python3.14
"$BUILDPY" -c "import sys; assert sys.version.split()[0] == '$PYV'" || { echo "need the Mac's python3.14 at $PYV" >&2; exit 1; }

fetch() { # URL SHA256
	f=$B/dl/$(basename "$1")
	mkdir -p "$B/dl"
	[ -f "$f" ] || curl -sSL -o "$f" "$1"
	echo "$2  $f" | shasum -a 256 -c - >/dev/null || { echo "checksum failed: $f" >&2; rm -f "$f"; exit 1; }
}
fetch https://www.python.org/ftp/python/$PYV/Python-$PYV.tar.xz 3b48dac8fb59f62eaa67ac83c1eb12bda1b7a08406dd286e252c11a66be27f81
fetch https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz 9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23
fetch https://github.com/libffi/libffi/releases/download/v3.5.2/libffi-3.5.2.tar.gz f3a3082a23b37c293a4fcd1053147b371f2ff91fa7ea1b2a52e335676bac82dc
fetch https://www.sqlite.org/2025/sqlite-autoconf-3500400.tar.gz a3db587a1b92ee5ddac2f66b3edb41b26f9c867275782d46c3a088977d6a5b18

# zig as a cross toolchain autoconf can call (one word each)
GLIBC_TGT=${GLIBC_TGT:-arm-linux-gnueabihf.2.19}
PY_PREFIX=${PY_PREFIX:-/opt/python3}
T=$B/tc; mkdir -p "$T"
LINK_FIX=""
case "$GLIBC_TGT" in *.2.19)
	# Glibc <=2.21 ELF_DYNAMIC_DO_REL assumes .rel.plt immediately follows .rel.dyn when non-lazy (BIND_NOW / RTLD_NOW),
	# while LLD places .ARM.exidx between them; force .rel.plt contiguous after .rel.dyn.
	printf 'SECTIONS { .rel.plt : { *(.rel.plt) } } INSERT AFTER .rel.dyn;\n' >"$T/rel-contig.lds"
	LINK_FIX="-Qunused-arguments -Wl,-T,$T/rel-contig.lds"
	;;
esac
printf '#!/bin/sh\nexec zig cc -target %s -mcpu=cortex_a7 -Wno-error=date-time %s "$@"\n' "$GLIBC_TGT" "$LINK_FIX" >"$T/arm-cc"
printf '#!/bin/sh\nexec zig c++ -target %s -mcpu=cortex_a7 %s "$@"\n' "$GLIBC_TGT" "$LINK_FIX" >"$T/arm-c++"
printf '#!/bin/sh\nexec zig ar "$@"\n' >"$T/arm-ar"
printf '#!/bin/sh\nexec zig ranlib "$@"\n' >"$T/arm-ranlib"
chmod +x "$T"/arm-*
export CC=$T/arm-cc CXX=$T/arm-c++ AR=$T/arm-ar RANLIB=$T/arm-ranlib
SYS=$B/sys; mkdir -p "$SYS/lib" "$SYS/include"
J=$(sysctl -n hw.ncpu)

if [ ! -f "$SYS/lib/libz.a" ]; then
	rm -rf "$B/zlib-1.3.1"; tar -xzf "$B/dl/zlib-1.3.1.tar.gz" -C "$B"
	# (its configure sees Darwin and picks Apple's libtool as ar: compile the library's files directly)
	(cd "$B/zlib-1.3.1" && for c in adler32 crc32 deflate infback inffast inflate inftrees trees zutil compress \
		uncompr gzclose gzlib gzread gzwrite; do "$CC" -O2 -fPIC -DHAVE_UNISTD_H -DHAVE_STDARG_H -c $c.c -o $c.o; done &&
		"$AR" rcs "$SYS/lib/libz.a" *.o && cp zlib.h zconf.h "$SYS/include/")
fi
if [ ! -f "$SYS/lib/libffi.a" ]; then
	rm -rf "$B/libffi-3.5.2"; tar -xzf "$B/dl/libffi-3.5.2.tar.gz" -C "$B"
	(cd "$B/libffi-3.5.2" && CFLAGS="-O2 -fPIC" ./configure --host=arm-linux-gnueabihf --prefix="$SYS" \
		--disable-shared --enable-static --with-pic --disable-docs --disable-multi-os-directory >/dev/null &&
		make -j"$J" >/dev/null && make install >/dev/null)
fi
if [ ! -f "$SYS/lib/libsqlite3.a" ]; then
	rm -rf "$B/sqlite-autoconf-3500400"; tar -xzf "$B/dl/sqlite-autoconf-3500400.tar.gz" -C "$B"
	(cd "$B/sqlite-autoconf-3500400" &&
		"$CC" -O2 -fPIC -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_THREADSAFE=1 -c sqlite3.c -o sqlite3.o &&
		"$AR" rcs "$SYS/lib/libsqlite3.a" sqlite3.o && cp sqlite3.h sqlite3ext.h "$SYS/include/")
fi

P=$B/Python-$PYV
if [ ! -f "$P/Makefile" ]; then
	rm -rf "$P"; tar -xJf "$B/dl/Python-$PYV.tar.xz" -C "$B"
	cp "$HERE/build-python.site" "$B/config.site"
	(cd "$P" && CONFIG_SITE="$B/config.site" \
		CPPFLAGS="-I$SYS/include" LDFLAGS="-L$SYS/lib -s" \
		ZLIB_CFLAGS="-I$SYS/include" ZLIB_LIBS="-L$SYS/lib -lz" \
		LIBFFI_CFLAGS="-I$SYS/include" LIBFFI_LIBS="-L$SYS/lib -lffi" \
		LIBSQLITE3_CFLAGS="-I$SYS/include" LIBSQLITE3_LIBS="-L$SYS/lib -lsqlite3 -lm -lpthread" \
		./configure --host=arm-linux-gnueabihf --build="$(uname -m)-apple-darwin" --with-build-python="$BUILDPY" \
		--prefix="$PY_PREFIX" --with-pkg-config=no --without-ensurepip --disable-test-modules \
		--with-mimalloc --without-static-libpython >"$B/configure.log" 2>&1) ||
		{ tail -30 "$B/configure.log"; exit 1; }
fi
if [ ! -f "$P/python" ]; then
	(cd "$P" && make -j"$J" >"$B/make.log" 2>&1) || { tail -40 "$B/make.log"; exit 1; }
fi
rm -rf "$B/out"
(cd "$P" && make install DESTDIR="$B/out" >"$B/install.log" 2>&1) || { tail -30 "$B/install.log"; exit 1; }
O=$B/out$PY_PREFIX
# Trim what an app never needs on the device: tests, idle/turtle/tkinter, the docs' pydoc data, bytecode for
# the optimised levels.
rm -rf "$O/lib/python3.14/test" "$O/lib/python3.14/idlelib" "$O/lib/python3.14/tkinter" \
	"$O/lib/python3.14/turtledemo" "$O/lib/python3.14/ensurepip" "$O/share" "$O/include"
find "$O" -name '*.opt-1.pyc' -o -name '*.opt-2.pyc' | xargs rm -f
grep -E 'Following modules|_ssl|_hashlib|failed' "$B/make.log" | head -20 || true
du -sh "$O"
echo "built: $O"
